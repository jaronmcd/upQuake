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
#include "QuakeBotAir.h"
#include "QuakeBotSharedNavigation.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

void FQuakeBotAir::Reset()
{
    bTarget=false; bApproaching=false; NextSearch=ProgressTime=LastTime=-1.f;
}

bool FQuakeBotAir::Steer(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& ViewOffset,float Time,FQuakeCPlayerCommand& Command,
    bool& bFound,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotAirSteer);
    Error.Reset(); bFound=false;
    if (Entity<=0 || Origin.ContainsNaN() || ViewOffset.ContainsNaN() || !FMath::IsFinite(Time))
    { Error=TEXT("Invalid emergency swim state"); return false; }
    if (LastTime>=0.f && Time<LastTime) Reset();
    LastTime=Time;

    // Trigger touches are not modeled by hull traces. Capture a fresh list for
    // every active command; movers and other players are screened separately.
    TArray<FBox> LocalTriggers;
    const TArray<FBox>* Triggers=nullptr;
    if (SharedNavigation && NavigationGraph)
    {
        if (!SharedNavigation->Capture(Server,*NavigationGraph,Error)) return false;
        Triggers=&SharedNavigation->GetTriggers();
    }
    else
    {
        if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,LocalTriggers,Error)) return false;
        Triggers=&LocalTriggers;
    }
    const FVector Mins(-16,-16,-24),Maxs(16,16,32),Lower(-24,-24,-32),Upper(24,24,50);
    auto ClearSegment=[&](const FVector& Start,const FVector& End,bool& bClear) {
        bClear=false;
        FBox Bounds(ForceInit); Bounds+=Start+Lower; Bounds+=Start+Upper; Bounds+=End+Lower; Bounds+=End+Upper;
        for (const FBox& Trigger : *Triggers) if (Bounds.Intersect(Trigger)) return true;
        FQuakeCTraceResult Hit;
        if (!Trace.TraceEntityHull(Start,End,Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return true;
        // Do not deliberately swim through damaging liquid. The eye samples
        // also reject empty-looking targets separated by a solid partition.
        const int32 Samples=FMath::Max(1,FMath::CeilToInt(FVector::Distance(Start,End)/16.0));
        for (int32 I=1; I<=Samples; ++I)
        {
            const FVector Position=FMath::Lerp(Start,End,static_cast<double>(I)/Samples);
            const FVector SamplesAt[3]={Position+FVector(0,0,-23),Position+FVector(0,0,4),Position+ViewOffset};
            for (const FVector& Sample : SamplesAt)
            {
                int32 Contents=0;
                if (!Trace.PointContents(Sample,Contents,Error)) return false;
                if (Contents!=-1 && Contents!=-3) return true;
            }
        }
        bClear=true; return true;
    };
    auto CheckTarget=[&](bool& bClear) {
        bClear=false; int32 Contents=0;
        if (!Trace.PointContents(Surface+ViewOffset,Contents,Error)) return false;
        if (Contents!=-1) return true;
        bool bSegment=false;
        if (bApproaching)
        {
            if (!ClearSegment(Origin,Corner,bSegment)) return false;
            if (!bSegment) return true;
            if (!ClearSegment(Corner,Surface,bSegment)) return false;
            if (!bSegment) return true;
        }
        else
        {
            if (!ClearSegment(Origin,Surface,bSegment)) return false;
            if (!bSegment) return true;
        }
        bClear=true; return true;
    };

    if (bTarget)
    {
        if (bApproaching && FVector::DistSquared2D(Origin,Corner)<=12.0*12.0) bApproaching=false;
        bool bClear=false;
        if (!CheckTarget(bClear)) return false;
        if (!bClear) { bTarget=false; NextSearch=Time; }
        else if (ProgressTime>=0.f && Time-ProgressTime>=1.5f)
        {
            if (FVector::DistSquared(Origin,ProgressOrigin)<12.0*12.0) { bTarget=false; NextSearch=Time+.5f; }
            ProgressOrigin=Origin; ProgressTime=Time;
        }
    }
    if (!bTarget && Time>=NextSearch)
    {
        NextSearch=Time+.5f;
        // Directly above first, then eight directions at four distances.
        // The two-segment route handles a nearby opening under an overhang;
        // it does not attempt arbitrary multi-turn underwater paths.
        const FVector2D Directions[8]={FVector2D(1,0),FVector2D(0,1),FVector2D(-1,0),FVector2D(0,-1),
            FVector2D(.70710678,.70710678),FVector2D(-.70710678,.70710678),
            FVector2D(-.70710678,-.70710678),FVector2D(.70710678,-.70710678)};
        for (int32 Attempt=0; Attempt<33 && !bTarget; ++Attempt)
        {
            FVector Candidate=Origin;
            if (Attempt>0)
            {
                const int32 Index=Attempt-1; const double Distance=64.0*(1+Index/8);
                Candidate+=FVector(Directions[Index%8].X*Distance,Directions[Index%8].Y*Distance,0);
                bool bClear=false; if (!ClearSegment(Origin,Candidate,bClear)) return false;
                if (!bClear) continue;
            }
            // Check the eye, because QuakeC replenishes air as soon as the
            // player's eye is no longer submerged, even if feet remain wet.
            for (int32 Height=0; Height<=512; Height+=16)
            {
                const FVector Target=Candidate+FVector(0,0,Height); int32 Contents=0;
                if (!Trace.PointContents(Target+ViewOffset,Contents,Error)) return false;
                if (Contents==-2 || (Contents!=-1 && Contents!=-3)) break;
                if (Contents!=-1) continue;
                bool bClear=false; if (!ClearSegment(Candidate,Target,bClear)) return false;
                if (bClear) { Corner=Candidate; Surface=Target; bApproaching=Attempt>0; bTarget=true; ProgressOrigin=Origin; ProgressTime=Time; }
                break;
            }
        }
    }
    if (!bTarget)
    {
        if (SharedNavigation) SharedNavigation->RequestScout(Origin-FVector(0,0,24),Time);
        return true;
    }
    const FVector Target=bApproaching ? Corner : Surface;
    const FVector Delta=Target-Origin;
    const FVector PreviousAngles=Command.ViewAngles;
    Command=FQuakeCPlayerCommand(); Command.ViewAngles=PreviousAngles;
    if (Delta.SizeSquared2D()>4.0*4.0)
    {
        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
        Command.ForwardMove=static_cast<float>(FMath::Min(200.0,Delta.Size2D()*4.0));
    }
    if (!bApproaching && Delta.Z>2.0) Command.UpMove=200.f;
    bFound=true; return true;
}
