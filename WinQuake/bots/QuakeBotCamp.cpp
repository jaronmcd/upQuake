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
#include "QuakeBotCamp.h"
#include "QuakeBotPickups.h"
#include "QuakeBotNavigator.h"
#include "QuakeBotSenses.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeLevel.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    double TrafficValue(const FString& Class)
    {
        if (Class.StartsWith(TEXT("item_artifact_")) || Class==TEXT("weapon_rocketlauncher") || Class==TEXT("weapon_lightning")) return 3.0;
        if (Class.StartsWith(TEXT("item_armor")) || Class==TEXT("item_health") || Class.StartsWith(TEXT("weapon_"))) return 2.0;
        if (FQuakeBotPickups::IsNative(Class)) return 2.0;
        if (Class==TEXT("item_rockets") || Class==TEXT("item_cells")) return 1.0;
        return 0.0;
    }
}

bool FQuakeBotCamp::Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
    const FQuakeBotNavigation& Graph,const FQuakeBotNavigation::FWorldFit& Fit,
    FQuakeBotNavigator& Navigator,int32 Entity,const FVector& Origin,const FVector* PredictedTraffic,FResult& Out,FString& Error,double MinSightRange)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotCampPlan);
    Out=FResult(); Error.Reset();
    const auto& Nodes=Graph.GetNodes(); const auto& Links=Graph.GetLinks();
    if (!Fit.bCompatible || Fit.NodeClear.Num()!=Nodes.Num() || Entity<=0 || !Server.GetHost().IsAlive(Entity) || Origin.ContainsNaN())
    { Error=TEXT("Invalid bot camp state"); return false; }
    AQuakeLevel* Level=Trace.GetLevel();
    if (!Level) return true;
    // Map-authored pickup spawns are static layout knowledge. Never inspect
    // current unseen item edicts: a dropped item or a pickup disappearing
    // would otherwise reveal information the bot has not observed.
    struct FHotspot { FVector Position; double Value; };
    TArray<FHotspot> Hotspots;
    for (const FQuakeEntity& Spawn : Level->Entities)
    {
        const FString* Class=Spawn.Properties.Find(TEXT("classname"));
        const FString* Text=Spawn.Properties.Find(TEXT("origin"));
        if (!Class || !Text) continue;
        const double Value=TrafficValue(*Class);
        if (Value<=0) continue;
        TArray<FString> Components; Text->ParseIntoArrayWS(Components);
        if (Components.Num()!=3) continue;
        const FVector Position=AQuakeLevel::ParseOrigin(*Text);
        if (!Position.ContainsNaN() && Position.GetAbsMax()<=MAX_flt && FVector::DistSquared(Position,Origin)<1536.0*1536.0)
            Hotspots.Add({Position+FVector(0,0,16),Value});
    }
    Hotspots.Sort([&](const FHotspot& A,const FHotspot& B) {
        return FVector::DistSquared(A.Position,Origin)<FVector::DistSquared(B.Position,Origin);
    });
    // Keep the expensive line-of-sight tests bounded per planning turn.
    if (Hotspots.Num()>8) Hotspots.SetNum(8);
    if (PredictedTraffic && !PredictedTraffic->ContainsNaN() &&
        FVector::DistSquared(*PredictedTraffic,Origin)<1536.0*1536.0) Hotspots.Insert({*PredictedTraffic+FVector(0,0,16),4.0},0);
    if (Hotspots.IsEmpty()) return true;
    TArray<FBox> Unsafe;
    if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Unsafe,Error)) return false;
    struct FNearby { int32 Node; double Distance; };
    TArray<FNearby> Nearby;
    for (int32 I=0; I<Nodes.Num(); ++I)
    {
        if (!Fit.NodeClear[I] || Nodes[I].LinkCount<=0) continue;
        const double Distance=FVector::DistSquared(Origin,Nodes[I].Origin+FVector(0,0,24));
        if (Distance>=64.0*64.0 && Distance<=896.0*896.0) Nearby.Add({I,Distance});
    }
    Nearby.Sort([](const FNearby& A,const FNearby& B) { return A.Distance<B.Distance; });
    struct FSpot { int32 Node,Exit,Light; FVector Watch; double Score; };
    TArray<FSpot> Spots;
    const FVector Directions[4]={FVector(1,0,0),FVector(-1,0,0),FVector(0,1,0),FVector(0,-1,0)};
    for (int32 I=0; I<FMath::Min(48,Nearby.Num()); ++I)
    {
        const int32 Node=Nearby[I].Node; const auto& N=Nodes[Node];
        const FVector Position=N.Origin+FVector(0,0,24),Eye=Position+FVector(0,0,22);
        int32 Exit=INDEX_NONE;
        for (int32 J=0; J<N.LinkCount; ++J)
        {
            const int32 Link=N.FirstLink+J;
            if (Links.IsValidIndex(Link) && Links[Link].Type==0 && Fit.NodeClear.IsValidIndex(Links[Link].Target) && Fit.NodeClear[Links[Link].Target])
            { Exit=Links[Link].Target; break; }
        }
        if (Exit==INDEX_NONE) continue;
        const int32 Light=FQuakeBotSenses::SampleLight(Trace,Position);
        if (Light>96) continue;
        const FBox Body(Position+FVector(-24,-24,-32),Position+FVector(24,24,40));
        bool bUnsafe=false;
        for (const FBox& Box : Unsafe) if (Body.Intersect(Box)) { bUnsafe=true; break; }
        if (bUnsafe) continue;
        int32 Feet=0,Eyes=0;
        if (!Trace.PointContents(Position+FVector(0,0,-23),Feet,Error) || !Trace.PointContents(Eye,Eyes,Error)) return false;
        if (Feet!=-1 || Eyes!=-1) continue;
        FQuakeCTraceResult Floor,Standing;
        if (!Trace.TraceWorldHull(Position+FVector(0,0,2),Position-FVector(0,0,40),FVector(-16,-16,-24),FVector(16,16,32),Floor,Error) ||
            !Trace.TraceEntityHull(Position,Position,FVector(-16,-16,-24),FVector(16,16,32),0,Entity,Standing,Error)) return false;
        if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1 || Floor.PlaneNormal.Z<.7 || Standing.bStartSolid || Standing.bAllSolid) continue;
        // Texture classification is only used to reject surfaces explicitly
        // classified as sky/liquid/non-surface. It does not imply cover strength.
        if (Level->SurfaceOnLine(Position,Position-FVector(0,0,80))==EQuakeSurface::None) continue;
        bool bCover=false;
        for (const FVector& Direction : Directions)
        {
            FQuakeCTraceResult Wall;
            if (!Trace.TraceWorldHull(Eye,Eye+Direction*96,FVector::ZeroVector,FVector::ZeroVector,Wall,Error)) return false;
            if (!Wall.bStartSolid && !Wall.bAllSolid && Wall.Fraction<1.f) { bCover=true; break; }
        }
        if (!bCover) continue;
        double Best=0; FVector Watch=FVector::ZeroVector;
        for (const FHotspot& Hotspot : Hotspots)
        {
            const double Distance=FVector::Distance(Eye,Hotspot.Position);
            if (Distance<MinSightRange || Distance>768) continue;
            FQuakeCTraceResult Sight;
            if (!Trace.TraceLine(Eye,Hotspot.Position,0,Entity,Sight,Error)) return false;
            if (Sight.bStartSolid || Sight.bAllSolid || Sight.Fraction<.99f) continue;
            const double Value=Hotspot.Value/(1.0+Distance/512.0);
            if (Value>Best) { Best=Value; Watch=Hotspot.Position; }
        }
        if (Best<=0) continue;
        const double Score=Best*100.0+(96-Light)*.5-FMath::Sqrt(Nearby[I].Distance)*.04;
        Spots.Add({Node,Exit,Light,Watch,Score});
    }
    Spots.Sort([](const FSpot& A,const FSpot& B) { return A.Score>B.Score; });
    for (int32 I=0; I<FMath::Min(3,Spots.Num()); ++I)
    {
        const FSpot& Spot=Spots[I]; FString Ignored;
        // A vantage must have a live usable way out, not just a route in.
        if (!Navigator.SetGoal(Nodes[Spot.Node].Origin+FVector(0,0,24),Spot.Exit,Trace,Ignored) ||
            !Navigator.SetGoal(Origin,Spot.Node,Trace,Ignored)) continue;
        Out.bFound=true; Out.Node=Spot.Node; Out.WatchPoint=Spot.Watch; Out.Light=Spot.Light;
        break;
    }
    return true;
}

bool FQuakeBotCamp::Predict(const FQuakeCHullTrace& Trace,const FVector& Observed,const FVector& Velocity,
    float Age,FVector& Out,FString& Error)
{
    Error.Reset(); Out=Observed;
    if (Observed.ContainsNaN() || Velocity.ContainsNaN() || !FMath::IsFinite(Age) || Age<0.f || Age>8.f)
    { Error=TEXT("Invalid observed bot traffic"); return false; }
    FVector Motion=Velocity; Motion.Z=0;
    Motion=Motion.GetClampedToMaxSize(320.0);
    const FVector End=Observed+Motion*FMath::Clamp(static_cast<double>(Age)+.4,0.0,1.5);
    FQuakeCTraceResult Hit;
    if (!Trace.TraceWorldHull(Observed,End,FVector::ZeroVector,FVector::ZeroVector,Hit,Error)) return false;
    if (!Hit.bStartSolid && !Hit.bAllSolid) Out=Hit.Fraction<1.f ? Hit.EndPosition : End;
    return true;
}

bool FQuakeBotCamp::StillUseful(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& Watch,bool& bUseful,FString& Error,bool bCheckSight)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotCampCheck);
    Error.Reset(); bUseful=false;
    if (Origin.ContainsNaN() || Watch.ContainsNaN() || Entity<=0 || !Server.GetHost().IsAlive(Entity))
    { Error=TEXT("Invalid occupied bot camp"); return false; }
    if (FQuakeBotSenses::SampleLight(Trace,Origin)>112) return true;
    int32 Contents=0;
    if (!Trace.PointContents(Origin+FVector(0,0,-23),Contents,Error)) return false;
    if (Contents!=-1) return true;
    FQuakeCTraceResult Floor;
    if (!Trace.TraceWorldHull(Origin+FVector(0,0,2),Origin-FVector(0,0,40),FVector(-16,-16,-24),FVector(16,16,32),Floor,Error)) return false;
    if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1 || Floor.PlaneNormal.Z<.7) return true;
    if (bCheckSight)
    {
        FQuakeCTraceResult Sight;
        if (!Trace.TraceLine(Origin+FVector(0,0,22),Watch,0,Entity,Sight,Error)) return false;
        if (Sight.bStartSolid || Sight.bAllSolid || Sight.Fraction<.99f) return true;
    }
    TArray<FBox> Unsafe;
    if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Unsafe,Error)) return false;
    const FBox Body(Origin+FVector(-24,-24,-32),Origin+FVector(24,24,40));
    for (const FBox& Box : Unsafe) if (Body.Intersect(Box)) return true;
    bUseful=true; return true;
}
