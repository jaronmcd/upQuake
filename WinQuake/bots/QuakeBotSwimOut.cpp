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
#include "QuakeBotSwimOut.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeBotWaterJump.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    // As far as a swim of the predictor's four seconds can take a bot, about.
    constexpr double Reach=640.0;
    constexpr int32 Predictions=3;
    constexpr float PickEvery=1.f,RefuseFor=6.f,ProgressEvery=1.5f,GiveUpAfter=6.f;
}

bool FQuakeBotSwimOut::Pick(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FQuakeBotNavigation& Graph,
    const FQuakeBotNavigation::FWorldFit& Fit,int32 Entity,const FVector& Origin,float Time,const FVector* Away,FString& Error)
{
    const auto& Nodes=Graph.GetNodes(); const FVector Height(0,0,24);
    // The surface over the swimmer: the first open air above it, through any
    // solid (a walkway in the water), so it's never taken lower than the
    // surface; with none, nothing is left out. QuakeC's water jump lifts a
    // player whose waist meets a wall and whose eyes clear it onto floor up
    // to about 30 above the surface, and the other games' about 20
    // (FQuakeBotWaterJump). Floor higher than that isn't got onto
    // from this water, and, nearer as the crow flies, it took every
    // prediction: in dm3's pool, the floors 250 above it, while the lip a
    // bot could climb out at was never tried.
    double Surface=TNumericLimits<double>::Max();
    for (double Z=Origin.Z-23.0; Z<=Origin.Z+1024.0; Z+=8.0)
    {
        int32 Contents=0;
        if (!Trace.PointContents(FVector(Origin.X,Origin.Y,Z),Contents,Error)) return false;
        if (Contents==-1) { Surface=Z; break; }
    }
    const double Highest=Surface+FQuakeBotWaterJump::Get().Highest()+12.0;
    struct FCandidate { int32 Node; double Rank; };
    TArray<FCandidate> Candidates;
    for (int32 Node=0; Node<Nodes.Num(); ++Node)
    {
        if (!Fit.NodeClear.IsValidIndex(Node) || !Fit.NodeClear[Node]) continue;
        if (const float* Until=Refused.Find(Node); Until && Time<*Until) continue;
        const FVector Stand=Nodes[Node].Origin+Height;
        const double Distance=FVector::Dist(Origin,Stand);
        if (Distance<24.0 || Distance>Reach) continue;
        // The predictor's dry arrival: feet and middle out of every liquid.
        int32 Feet=0,Middle=0;
        if (!Trace.PointContents(Stand-FVector(0,0,23),Feet,Error) || !Trace.PointContents(Stand+FVector(0,0,4),Middle,Error)) return false;
        if (Feet!=-1 || Middle!=-1) continue;
        if (Surface<TNumericLimits<double>::Max() && Nodes[Node].Origin.Z>Highest) continue;
        const double Off=Away ? FMath::Clamp(FVector::Dist(Stand,*Away)-FVector::Dist(Origin,*Away),-256.0,256.0) : 0.0;
        Candidates.Add({Node,Distance-Off*.5});
    }
    Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Rank<B.Rank; });
    for (int32 I=0; I<FMath::Min(Predictions,Candidates.Num()); ++I)
    {
        const int32 Node=Candidates[I].Node; const FVector Stand=Nodes[Node].Origin+Height;
        FQuakeBotWalkProbe::FSwimPrediction Prediction; bool bPredicted=false,bClear=false;
        if (!FQuakeBotWalkProbe::PredictSwim(Server,Trace,Entity,Origin,Stand,Prediction,bPredicted,Error)) return false;
        if (bPredicted && !FQuakeBotWalkProbe::IsSwimPathClear(Server,Trace,Entity,Prediction,bClear,Error)) return false;
        if (!bPredicted || !bClear) { Refused.Add(Node,Time+RefuseFor); continue; }
        Target=Stand; TargetNode=Node; bHasTarget=true; ProgressOrigin=Origin; ProgressTime=Time;
        return true;
    }
    return true;
}

bool FQuakeBotSwimOut::Steer(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FQuakeBotNavigation& Graph,
    const FQuakeBotNavigation::FWorldFit& Fit,int32 Entity,const FVector& Origin,float Water,float Time,
    const FVector* Away,FQuakeCPlayerCommand& Command,bool& bSteering,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotSwimOut);
    bSteering=false; Error.Reset();
    if (Origin.ContainsNaN() || !FMath::IsFinite(Time) || (Away && Away->ContainsNaN())) { Error=TEXT("Invalid swim-out state"); return false; }
    if (Water<1.f) { bHasTarget=false; TargetNode=INDEX_NONE; return true; }
    if (bHasTarget)
    {
        const FVector Delta=Target-Origin;
        if (Delta.SizeSquared2D()<=20.0*20.0 && FMath::Abs(Delta.Z)<=32.0) { bHasTarget=false; NextPick=Time; }
        else if (Time-ProgressTime>=ProgressEvery)
        {
            // A swim that has stopped closing in, or has run past what was
            // predicted, has met something the prediction didn't: another.
            const bool bCloser=FVector::Dist(Origin,Target)<FVector::Dist(ProgressOrigin,Target)-16.0;
            if (!bCloser) { Refused.Add(TargetNode,Time+RefuseFor); bHasTarget=false; NextPick=Time; }
            else { ProgressOrigin=Origin; ProgressTime=Time; }
        }
    }
    if (!bHasTarget && Time>=NextPick)
    {
        NextPick=Time+PickEvery;
        if (!Pick(Server,Trace,Graph,Fit,Entity,Origin,Time,Away,Error)) return false;
        if (bHasTarget) NextPick=Time+GiveUpAfter;
    }
    if (bHasTarget && Time>=NextPick) { Refused.Add(TargetNode,Time+RefuseFor); bHasTarget=false; NextPick=Time; }
    if (!bHasTarget) return true;
    // The predictor's input: facing the floor, full speed on, and up or down
    // as it swims to dry floor (FQuakeBotWalkProbe::SwimMove).
    const FVector Direction=Target-Origin;
    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
    Command.SideMove=0.f; Command.bJump=false;
    FQuakeBotWalkProbe::SwimMove(Origin,Target,FMath::TruncToInt(Water),true,Command.ForwardMove,Command.UpMove);
    // From under a roof, out to open water first; pressed into a corner, up
    // before on (FindClimbOpening).
    if (Water>=2.f)
    {
        bool bRoofed=false,bOpening=false,bRiseFirst=false; FVector Opening;
        const auto Sweep=[&](const FVector& A,const FVector& B,FQuakeCTraceResult& Hit,FString& E)
        { return Trace.TraceWorldHull(A,B,FVector(-16,-16,-24),FVector(16,16,32),Hit,E); };
        if (!FQuakeBotWalkProbe::FindClimbOpening(Sweep,Origin,Target,bRoofed,bOpening,Opening,bRiseFirst,Error)) return false;
        if (bOpening)
        {
            const FVector Way=Opening-Origin;
            Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Way.Y,Way.X)),0); Command.ForwardMove=320.f;
        }
        else if (bRiseFirst) Command.ForwardMove=0.f;
    }
    bSteering=true; return true;
}
