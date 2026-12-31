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
#include "QuakeBotScout.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCUserMove.h"

UE::Tasks::TTask<FQuakeBotScout::FResult> FQuakeBotScout::Begin(
    TUniquePtr<const FQuakeCHullTrace::FStaticSnapshot> Snapshot,TArray<FVector> FloorNodes,
    TArray<TPair<int32,int32>> ExistingLinks,int32 MaxProbes,FCancelRef Cancel,int64 Cursor,TOptional<FVector> Focus,TArray<uint8> ClearNodes)
{
    return UE::Tasks::Launch(TEXT("QuakeBotScoutNavigation"),
        [World=MoveTemp(Snapshot),Nodes=MoveTemp(FloorNodes),Links=MoveTemp(ExistingLinks),MaxProbes,Cancel,Cursor,Focus,Clear=MoveTemp(ClearNodes),Player=FQuakeCUserMove::GetGame()]() mutable {
        const FQuakeCUserMove::FPlaying Playing(Player);
        FResult Result; Result.Game=FQuakeCUserMove::GetGame();
        if (Cancel->IsCanceled()) { Result.bCanceled=true; return Result; }
        if (!World || Nodes.Num()>16384 || Links.Num()>1000000 || MaxProbes<1 || MaxProbes>2048 || Cursor<0 ||
            (!Clear.IsEmpty() && Clear.Num()!=Nodes.Num()) || (Focus.IsSet() && (Focus->ContainsNaN() || Focus->GetAbsMax()>1000000.0)))
        { Result.Error=TEXT("Invalid scout inputs or probe budget"); return Result; }
        for (const FVector& Node : Nodes)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return Result; }
            if (Node.ContainsNaN() || Node.GetAbsMax()>1000000.0)
            { Result.Error=TEXT("Invalid scout node coordinates"); return Result; }
        }

        auto Key=[](int32 From,int32 To) { return (uint64(uint32(From))<<32)|uint32(To); };
        TSet<uint64> Existing; Existing.Reserve(Links.Num());
        TArray<int32> Parent; Parent.Reserve(Nodes.Num());
        for (int32 I=0; I<Nodes.Num(); ++I) Parent.Add(I);
        auto Root=[&](int32 Index) {
            while (Parent[Index]!=Index) { Parent[Index]=Parent[Parent[Index]]; Index=Parent[Index]; }
            return Index;
        };
        for (const auto& Link : Links)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return Result; }
            if (!Nodes.IsValidIndex(Link.Key) || !Nodes.IsValidIndex(Link.Value))
            { Result.Error=TEXT("Invalid scout link indices"); return Result; }
            Existing.Add(Key(Link.Key,Link.Value));
            const int32 A=Root(Link.Key),B=Root(Link.Value); if (A!=B) Parent[A]=B;
        }

        const FVector Height(0,0,24),Mins(-16,-16,-24),Maxs(16,16,32);
        if (Clear.IsEmpty()) Clear.Init(1,Nodes.Num());
        TArray<int8> Types; Types.Init(-1,Nodes.Num()); // Unknown, invalid, dry, water.
        auto Inspect=[&](const FVector& Center,int8& Type) {
            Type=1;
            for (double Z : {-23.0,4.0,24.0})
            {
                int32 Contents=0;
                if (!World->PointContents(Center+FVector(0,0,Z),Contents,Result.Error)) return false;
                if (Contents!=-1 && Contents!=-3) { Type=0; return true; }
                if (Contents==-3) Type=2;
            }
            return true;
        };
        auto NodeType=[&](int32 Index) {
            if (!Clear[Index]) return int8(0);
            if (Types[Index]<0)
            {
                int8 Type;
                if (!Inspect(Nodes[Index]+Height,Type)) return int8(-1);
                Types[Index]=Type;
            }
            return Types[Index];
        };
        auto PairFits=[&](int32 From,int32 To) {
            if (!Clear[From] || !Clear[To]) return false;
            const FVector Delta=Nodes[To]-Nodes[From];
            if (Delta.SizeSquared()<24.0*24.0 || Delta.SizeSquared2D()>192.0*192.0 || FMath::Abs(Delta.Z)>192.0) return false;
            const int8 A=NodeType(From); if (A<0) return false;
            const int8 B=NodeType(To);
            if (A<=0 || B<=0) return false;
            return A==2 || B==2 ? Delta.SizeSquared()>=40.0*40.0 : Delta.SizeSquared2D()>=24.0*24.0 && FMath::Abs(Delta.Z)<=48.0;
        };
        auto Probe=[&](int32 From,int32 To,bool& bArrived,FBox& Bounds,EQuakeBotNavTraversal& Kind,int32 ProbeLimit=MAX_int32) {
            bArrived=false; Bounds=FBox(ForceInit); Kind=EQuakeBotNavTraversal::Walk;
            const int32 Limit=FMath::Min(MaxProbes,ProbeLimit);
            if (Result.Probed>=Limit) return true;
            bool bWater=false;
            if (Types[From]!=2 && Types[To]!=2)
            {
                ++Result.Probed;
                if (!FQuakeBotWalkProbe::SimulateSettled(*World,Nodes[From]+Height,Nodes[To]+Height,bArrived,Result.Error,&bWater,&Bounds)) return false;
                if (!bWater) { bArrived &= Bounds.IsValid!=0; return true; }
                bArrived=false; Bounds=FBox(ForceInit);
                if (Result.Probed>=Limit) return true;
            }
            ++Result.Probed; Kind=EQuakeBotNavTraversal::Swim;
            FVector Last=Nodes[From]+Height;
            if (!FQuakeBotWalkProbe::SimulateSwim(*World,Nodes[From]+Height,Nodes[To]+Height,bArrived,bWater,Bounds,Result.Error,&Last)) return false;
            bArrived &= bWater && Bounds.IsValid;
            // A loose vertical arrival tolerance must not mistake being under
            // a dry ledge for completing its water exit.
            if (bArrived && Types[To]==1)
            {
                int8 LastType;
                if (!Inspect(Last,LastType)) return false;
                bArrived=LastType==1 && FMath::Abs(Last.Z-(Nodes[To].Z+24))<=8.0;
            }
            return true;
        };

        if (Focus.IsSet())
        {
            const int32 OriginalNodes=Nodes.Num();
            // Dry supports and body-clear water layers share the same local
            // grid. Points become usable only through simulated return pairs.
            auto AddPoint=[&](const FVector& Center,int8 RequiredType) {
                if (Result.AddedNodes.Num()>=256 || Nodes.Num()>=16384) return true;
                int8 Type;
                if (!Inspect(Center,Type)) return false;
                if (Type!=RequiredType) return true;
                FQuakeCTraceResult Fit;
                if (!World->TraceWorldHull(Center,Center,Mins,Maxs,Fit,Result.Error)) return false;
                if (Fit.bStartSolid || Fit.bAllSolid) return true;
                const FVector Floor=Center-Height;
                for (int32 I=0; I<Nodes.Num(); ++I)
                    if (Clear[I] && Nodes[I].Equals(Floor,1.0)) return true;
                Parent.Add(Nodes.Num());
                Nodes.Add(Floor); Clear.Add(1); Types.Add(Type); Result.AddedNodes.Add(Floor);
                return true;
            };
            for (int32 Ring=0; Ring<=3; ++Ring)
                for (int32 X=-Ring; X<=Ring; ++X) for (int32 Y=-Ring; Y<=Ring; ++Y)
                {
                    if (FMath::Max(FMath::Abs(X),FMath::Abs(Y))!=Ring) continue;
                    if (Cancel->IsCanceled()) { Result.bCanceled=true; return Result; }
                    const FVector Seed=Focus.GetValue()+FVector(X*64,Y*64,24);
                    for (double Z : {0.0,64.0,128.0})
                    {
                        FQuakeCTraceResult Hit;
                        if (!World->TraceWorldHull(Seed+FVector(0,0,Z+18),Seed+FVector(0,0,Z-64),Mins,Maxs,Hit,Result.Error)) return Result;
                        if (!Hit.bStartSolid && !Hit.bAllSolid && Hit.Fraction<1.f && Hit.PlaneNormal.Z>=.7 && !AddPoint(Hit.EndPosition,1)) return Result;
                    }
                    for (double Z : {0.0,-64.0,64.0,-128.0,128.0})
                        if (!AddPoint(Seed+FVector(0,0,Z),2)) return Result;
                    // Locate a nearby water-to-air boundary, then place a
                    // swimming body with eyes above it and its waist submerged.
                    int32 Previous=0;
                    for (int32 Z=-128; Z<=192; Z+=16)
                    {
                        int32 Contents=0;
                        if (!World->PointContents(Seed+FVector(0,0,Z),Contents,Result.Error)) return Result;
                        if (Previous==-3 && Contents==-1)
                        {
                            double Low=Z-16,High=Z;
                            for (int32 I=0; I<5; ++I)
                            {
                                const double Mid=(Low+High)*.5; int32 Middle=0;
                                if (!World->PointContents(Seed+FVector(0,0,Mid),Middle,Result.Error)) return Result;
                                if (Middle==-3) Low=Mid; else High=Mid;
                            }
                            if (!AddPoint(Seed+FVector(0,0,High-20),2)) return Result;
                            break;
                        }
                        Previous=Contents;
                    }
                }
            struct FPair { int32 From,To; double Priority; }; TArray<FPair> Pairs;
            for (int32 From=0; From<Nodes.Num(); ++From)
            {
                if (Cancel->IsCanceled()) { Result.Candidates.Reset(); Result.bCanceled=true; return Result; }
                if (!Clear[From] || FVector::DistSquared(Nodes[From],Focus.GetValue())>320.0*320.0) continue;
                for (int32 To=From+1; To<Nodes.Num() && Result.Examined<262144; ++To)
                {
                    ++Result.Examined;
                    const double Distance=FVector::DistSquared(Nodes[From],Nodes[To]);
                    const bool bPairFits=PairFits(From,To);
                    if (!Result.Error.IsEmpty()) return Result;
                    if (!bPairFits || (Existing.Contains(Key(From,To)) && Existing.Contains(Key(To,From)))) continue;
                    Pairs.Add({From,To,Distance+FMath::Min(FVector::DistSquared2D(Nodes[From],Focus.GetValue()),FVector::DistSquared2D(Nodes[To],Focus.GetValue()))});
                    if (Pairs.Num()>=8192) break;
                }
                if (Pairs.Num()>=8192 || Result.Examined>=262144) break;
            }
            if (!Result.Error.IsEmpty()) return Result;
            Pairs.Sort([](const FPair& A,const FPair& B) { return A.Priority==B.Priority ? (A.From==B.From ? A.To<B.To : A.From<B.From) : A.Priority<B.Priority; });
            TSet<uint64> Published,Attempted;
            TArray<uint8> Connected,Degree;
            TArray<uint16> Bearings;
            Connected.Init(0,Nodes.Num()); Degree.Init(0,Nodes.Num()); Bearings.Init(0,Nodes.Num());
            for (int32 I=0; I<OriginalNodes; ++I) Connected[I]=Clear[I];
            auto Bearing=[&](int32 From,int32 To) {
                const FVector Delta=Nodes[To]-Nodes[From];
                if (FMath::Abs(Delta.Z)>Delta.Size2D()) return uint16(1<<(Delta.Z>0 ? 8 : 9));
                const double Angle=FMath::Atan2(Delta.Y,Delta.X)+PI;
                return uint16(1<<(FMath::FloorToInt(Angle/(PI/4.0))%8));
            };
            auto TryPair=[&](const FPair& Pair,int32 ProbeLimit=MAX_int32) {
                if (Cancel->IsCanceled()) { Result.Candidates.Reset(); Result.bCanceled=true; return false; }
                const uint64 PairKey=Key(Pair.From,Pair.To);
                if (Attempted.Contains(PairKey) || Degree[Pair.From]>=4 || Degree[Pair.To]>=4 ||
                    Result.Candidates.Num()+2>MaxBatchEdges || Result.Probed+2>FMath::Min(MaxProbes,ProbeLimit)) return true;
                // A handful of distinct exits is useful; a dense clique of
                // nearly parallel shortcuts spends capacity without coverage.
                const uint16 Forward=Bearing(Pair.From,Pair.To),Reverse=Bearing(Pair.To,Pair.From);
                if ((Bearings[Pair.From]&Forward) && (Bearings[Pair.To]&Reverse)) return true;
                Attempted.Add(PairKey);
                bool Arrived[2]={}; FBox Bounds[2]; EQuakeBotNavTraversal Kinds[2];
                for (int32 Direction=0; Direction<2; ++Direction)
                {
                    if (!Probe(Direction ? Pair.To : Pair.From,Direction ? Pair.From : Pair.To,Arrived[Direction],Bounds[Direction],Kinds[Direction],ProbeLimit)) return false;
                }
                // New coverage must also have a predicted way back. Successful
                // traversals are still recorded separately for each direction.
                if (!Arrived[0] || !Arrived[1]) return true;
                const int32 FromRoot=Root(Pair.From),ToRoot=Root(Pair.To);
                if (FromRoot!=ToRoot) Parent[FromRoot]=ToRoot;
                Connected[Pair.From]=Connected[Pair.To]=1;
                ++Degree[Pair.From]; ++Degree[Pair.To];
                Bearings[Pair.From]|=Forward; Bearings[Pair.To]|=Reverse;
                const bool bSwimPair=Kinds[0]==EQuakeBotNavTraversal::Swim || Kinds[1]==EQuakeBotNavTraversal::Swim;
                for (int32 Direction=0; Direction<2; ++Direction)
                {
                    const int32 From=Direction ? Pair.To : Pair.From,To=Direction ? Pair.From : Pair.To;
                    const uint64 Edge=Key(From,To);
                    // The roster needs both proofs even when a base edge
                    // already has these endpoints; its traversal may differ.
                    if ((bSwimPair || !Existing.Contains(Edge)) && !Published.Contains(Edge))
                    { Result.Candidates.Add({From,To,Bounds[Direction],Kinds[Direction]}); Published.Add(Edge); }
                }
                return true;
            };
            // Preserve a small allowance for surface exits between existing
            // anchors, then spend most of the batch extending their coverage.
            const int32 TransitionBudget=FMath::Max(2,MaxProbes/4);
            for (const FPair& Pair : Pairs)
            {
                if (Result.Candidates.Num()>=4 || Result.Probed>=TransitionBudget) break;
                if (Pair.From>=OriginalNodes || Pair.To>=OriginalNodes || Types[Pair.From]==Types[Pair.To]) continue;
                if (!TryPair(Pair)) return Result;
            }
            // A failed position may already sit beside two disconnected
            // regions. Reserve a small part of the survey for joining those
            // existing anchors before nearby new leaves consume the budget.
            // Component membership ranks work only: both actual directions
            // still need independent movement proofs and later live checks.
            int32 FocusAnchor=INDEX_NONE; double FocusDistance=320.0*320.0;
            for (int32 I=0; I<OriginalNodes; ++I)
            {
                const double Distance=FVector::DistSquared(Nodes[I],Focus.GetValue());
                if (!Clear[I] || Distance>=FocusDistance) continue;
                const int8 Type=NodeType(I);
                if (Type<0) return Result;
                if (Type>0) { FocusAnchor=I; FocusDistance=Distance; }
            }
            const int32 BeforeBridgeEdges=Result.Candidates.Num(),BeforeBridgeProbes=Result.Probed;
            const int32 BridgeProbeBudget=FMath::Max(2,MaxProbes/4);
            for (const FPair& Pair : Pairs)
            {
                if (FocusAnchor==INDEX_NONE || Result.Candidates.Num()>=BeforeBridgeEdges+8 ||
                    Result.Probed+2>BeforeBridgeProbes+BridgeProbeBudget || Result.Probed+2>MaxProbes) break;
                if (Pair.From>=OriginalNodes || Pair.To>=OriginalNodes) continue;
                const int32 FromRoot=Root(Pair.From),ToRoot=Root(Pair.To),FocusRoot=Root(FocusAnchor);
                if (FromRoot==ToRoot || (FromRoot!=FocusRoot && ToRoot!=FocusRoot)) continue;
                if (!TryPair(Pair,BeforeBridgeProbes+BridgeProbeBudget)) return Result;
            }
            // Short submerged steps must not consume every slot before a
            // newly sampled surface exit gets considered. Reserve at most
            // four return pairs for transitions with a submerged body, still
            // extending only from an existing or already connected anchor.
            const int32 BeforeTransitions=Result.Candidates.Num();
            TArray<int8> BodyWater; BodyWater.Init(-1,Nodes.Num());
            auto Submerged=[&](int32 Index) {
                if (BodyWater[Index]>=0) return BodyWater[Index]!=0;
                int32 Feet=0,Middle=0;
                if (!World->PointContents(Nodes[Index]+Height-FVector(0,0,23),Feet,Result.Error) ||
                    !World->PointContents(Nodes[Index]+Height+FVector(0,0,4),Middle,Result.Error)) return false;
                BodyWater[Index]=Feet==-3 && Middle==-3 ? 1 : 0; return BodyWater[Index]!=0;
            };
            for (int32 Pass=0; Pass<4 && Result.Candidates.Num()<BeforeTransitions+8 && Result.Probed<TransitionBudget; ++Pass)
            {
                const int32 Before=Result.Candidates.Num();
                for (const FPair& Pair : Pairs)
                {
                    if (Result.Candidates.Num()>=BeforeTransitions+8 || Result.Probed>=TransitionBudget) break;
                    if (Types[Pair.From]==Types[Pair.To] || Connected[Pair.From]==Connected[Pair.To]) continue;
                    if (!Submerged(Types[Pair.From]==2 ? Pair.From : Pair.To))
                    { if (!Result.Error.IsEmpty()) return Result; continue; }
                    if (!TryPair(Pair)) return Result;
                }
                if (Result.Candidates.Num()==Before) break;
            }
            for (int32 Pass=0; Pass<MaxBatchNodes && Result.Candidates.Num()<MaxBatchEdges-8 && Result.Probed+2<=MaxProbes; ++Pass)
            {
                const int32 Before=Result.Candidates.Num();
                for (const FPair& Pair : Pairs)
                {
                    if (Cancel->IsCanceled()) { Result.Candidates.Reset(); Result.bCanceled=true; return Result; }
                    if (Result.Candidates.Num()>=MaxBatchEdges-8 || Result.Probed+2>MaxProbes) break;
                    if (Connected[Pair.From]==Connected[Pair.To]) continue;
                    if (!TryPair(Pair)) return Result;
                }
                if (Result.Candidates.Num()==Before) break;
            }
            // A few alternate directions connect nearby existing anchors and
            // keep the new coverage from becoming only a collection of leaves.
            for (const FPair& Pair : Pairs)
            {
                if (Result.Candidates.Num()+2>MaxBatchEdges || Result.Probed+2>MaxProbes) break;
                if (Cancel->IsCanceled()) { Result.Candidates.Reset(); Result.bCanceled=true; return Result; }
                if (!Connected[Pair.From] || !Connected[Pair.To]) continue;
                if (!TryPair(Pair)) return Result;
            }
            Result.bExhausted=true;
            if (Cancel->IsCanceled()) { Result.Candidates.Reset(); Result.bCanceled=true; }
            return Result;
        }
        // Interleave component bridges and shortcuts while advancing a cursor.
        // Both directions are tested separately; a successful walk need not
        // imply that the reverse direction can be followed.
        constexpr int32 MaxExamined=262144;
        TSet<uint64> Published;
        const int64 PerPass=int64(Nodes.Num())*FMath::Max(0,Nodes.Num()-1);
        Result.NextCursor=FMath::Min(Cursor,2*PerPass);
        while (Result.NextCursor<2*PerPass && Result.Probed<MaxProbes && Result.Examined<MaxExamined && Result.Candidates.Num()+2<=MaxBatchEdges)
        {
            const int64 At=Result.NextCursor++;
            const int64 PairAt=At/2;
            const int32 Pass=static_cast<int32>(At%2),Offset=1+static_cast<int32>(PairAt/Nodes.Num()),From=static_cast<int32>(PairAt%Nodes.Num());
            if (Cancel->IsCanceled()) { Result.Candidates.Reset(); Result.bCanceled=true; return Result; }
            ++Result.Examined;
            const int32 To=(From+Offset)%Nodes.Num();
            if (Existing.Contains(Key(From,To)) || Published.Contains(Key(From,To)) || ((Root(From)==Root(To)) != (Pass==1))) continue;
            if (!PairFits(From,To)) { if (!Result.Error.IsEmpty()) return Result; continue; }
            bool bArrived=false; FBox Bounds(ForceInit); EQuakeBotNavTraversal Kind;
            if (!Probe(From,To,bArrived,Bounds,Kind)) { Result.Candidates.Reset(); return Result; }
            if (!bArrived) continue;
            if (Kind==EQuakeBotNavTraversal::Swim)
            {
                // Even an old graph node may be a submerged dead end. Admit
                // swimming only with a predicted return, preserving both
                // directions together for the roster's capacity check.
                bool bReturn=false; FBox ReturnBounds(ForceInit); EQuakeBotNavTraversal ReturnKind;
                if (!Probe(To,From,bReturn,ReturnBounds,ReturnKind)) { Result.Candidates.Reset(); return Result; }
                if (!bReturn) continue;
                if (!Published.Contains(Key(To,From)))
                { Result.Candidates.Add({To,From,ReturnBounds,ReturnKind}); Published.Add(Key(To,From)); }
            }
            Result.Candidates.Add({From,To,Bounds,Kind}); Published.Add(Key(From,To));
        }
        Result.bExhausted=Result.NextCursor>=2*PerPass;
        if (Cancel->IsCanceled()) { Result.Candidates.Reset(); Result.bCanceled=true; }
        return Result;
    }, UE::Tasks::ETaskPriority::BackgroundNormal);
}
