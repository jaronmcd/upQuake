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
#include "QuakeBotBlindFire.h"
#include "QuakeCHullTrace.h"
#include "QuakeCHost.h"
#include "QuakeBotSenses.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    const FVector PlayerMins(-16,-16,-24),PlayerMaxs(16,16,32);
    constexpr int32 ContentsSky=-6;
    constexpr double StepHeight=18.0,EyeHeight=22.0;
    constexpr double BlastRadius=160.0,BlastDamage=120.0;
}

bool FQuakeBotBlindFire::Hideouts(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Eye,const FVector& View,double FieldOfView,
    const FVector& Seen,const FVector& Velocity,double Ahead,TArray<FPlace>& Out,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotBlindFireHideouts);
    Error.Reset(); Out.Reset();
    if (Eye.ContainsNaN() || Seen.ContainsNaN() || Velocity.ContainsNaN() || !FMath::IsFinite(Ahead) || Ahead<0.0)
    { Error=TEXT("Invalid estimate of an unseen opponent"); return false; }
    const FVector Going=FVector(Velocity.X,Velocity.Y,0).GetClampedToMaxSize(320.0);
    const FVector Way=Going.GetSafeNormal2D();
    const double Pace=Going.Size2D()/320.0;
    const double Run=FMath::Min(320.0*Ahead,480.0);
    auto Hidden=[&](const FVector& Place,bool& bHidden) {
        bHidden=!FQuakeBotSenses::InViewCone(View,Place+FVector(0,0,EyeHeight)-Eye,FieldOfView);
        if (bHidden) return true;
        FQuakeCTraceResult Line;
        if (!Trace.TraceLine(Eye,Place+FVector(0,0,EyeHeight),1,Entity,Line,Error)) return false;
        bHidden=Line.bStartSolid || Line.bAllSolid || Line.Fraction<1.f;
        if (!bHidden) return true;
        if (!Trace.TraceLine(Eye,Place,1,Entity,Line,Error)) return false;
        bHidden=Line.bStartSolid || Line.bAllSolid || Line.Fraction<1.f;
        return true;
    };
    // Keep the nearest visible approach on the same floor as the cue.
    // It is useful only if a runner can also reach cover beside it.
    FVector Opening=FVector::ZeroVector;
    double OpeningDistance=160.;
    auto Add=[&](const FVector& Place,const FVector& Direction) {
        bool bHidden=false;
        if (!Hidden(Place,bHidden)) return false;
        if (bHidden)
            Out.Add({Place,(1.0-Pace)+Pace*(.2+2.8*FMath::Max(0.0,FVector::DotProduct(Direction,Way)))});
        else if (FMath::Abs(Place.Z-Seen.Z)<=StepHeight && FVector::Dist2D(Place,Seen)<OpeningDistance)
        {
            Opening=Place;
            OpeningDistance=FVector::Dist2D(Place,Seen);
        }
        return true;
    };
    if (!Add(Seen,FVector::ZeroVector)) return false;
    if (Run<16.0) return true;
    // Up a step's height above the floor, across, and down onto whatever is
    // below, as a walk goes up a stair or off a ledge.
    FQuakeCTraceResult Up;
    if (!Trace.TraceWorldHull(Seen,Seen+FVector(0,0,StepHeight),PlayerMins,PlayerMaxs,Up,Error)) return false;
    if (Up.bStartSolid || Up.bAllSolid) return true;
    // A runner cutting behind a corner often continues along the wall.
    // Project only the last observed motion, sliding the remaining travel
    // along the first obstruction. Fade this evidence as the sighting ages.
    if (Pace>.35 && Ahead<1.5)
    {
        FQuakeCTraceResult Along,Floor;
        const FVector Travel=Going*Ahead;
        if (!Trace.TraceWorldHull(Up.EndPosition,Up.EndPosition+Travel,PlayerMins,PlayerMaxs,Along,Error)) return false;
        if (!Along.bStartSolid && !Along.bAllSolid)
        {
            FVector Stop=Along.EndPosition;
            if (Along.Fraction<1.f)
            {
                const FVector Remaining=Travel*(1.0-Along.Fraction);
                const FVector Slide=Remaining-Along.PlaneNormal*FVector::DotProduct(Remaining,Along.PlaneNormal);
                FQuakeCTraceResult Around;
                if (!Trace.TraceWorldHull(Stop,Stop+Slide,PlayerMins,PlayerMaxs,Around,Error)) return false;
                if (!Around.bStartSolid && !Around.bAllSolid) Stop=Around.EndPosition;
            }
            if (!Trace.TraceWorldHull(Stop,Stop-FVector(0,0,256),PlayerMins,PlayerMaxs,Floor,Error)) return false;
            if (!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f && Floor.PlaneNormal.Z>=.7)
            {
                bool bHidden=false;
                if (!Hidden(Floor.EndPosition,bHidden)) return false;
                if (bHidden) Out.Add({Floor.EndPosition,8.0*Pace*(1.5-Ahead)});
            }
        }
    }
    for (int32 Side=0; Side<12; ++Side)
    {
        const double Angle=Side*UE_PI/6.0;
        const FVector Direction(FMath::Cos(Angle),FMath::Sin(Angle),0);
        for (const double Reach : {Run*.5,Run})
        {
            FQuakeCTraceResult Across,Down;
            if (!Trace.TraceWorldHull(Up.EndPosition,Up.EndPosition+Direction*Reach,PlayerMins,PlayerMaxs,Across,Error)) return false;
            if (Across.bStartSolid || Across.bAllSolid) break;
            if (!Trace.TraceWorldHull(Across.EndPosition,Across.EndPosition-FVector(0,0,256.0),PlayerMins,PlayerMaxs,Down,Error)) return false;
            if (Down.bStartSolid || Down.bAllSolid || Down.Fraction>=1.f) break;
            if (!Add(Down.EndPosition,Direction)) return false;
            // Stopped short by a wall, the further place is the same one.
            if (Across.Fraction<1.f) break;
        }
    }
    // A player who ducked behind a corner can step back into the open
    // during rocket flight. Do not infer a corner from the view cone alone.
    if (OpeningDistance<160. && Ahead<1.8 && !Out.IsEmpty())
    {
        bool bCanPeek=false;
        for (const FPlace& Place : Out)
        {
            if (FVector::Dist(Opening,Place.Origin)>160.) continue;
            FQuakeCTraceResult Cover;
            if (!Trace.TraceLine(Eye,Place.Origin,1,Entity,Cover,Error)) return false;
            if (Cover.Fraction>=1.f || Cover.bStartSolid || Cover.bAllSolid) continue;
            FQuakeCTraceResult Step;
            if (!Trace.TraceWorldHull(Place.Origin,Opening,PlayerMins,PlayerMaxs,Step,Error)) return false;
            if (Step.bStartSolid || Step.bAllSolid || Step.Fraction<1.f) continue;
            bCanPeek=true;
            break;
        }
        if (bCanPeek) Out.Add({Opening,6.0*(1.8-Ahead)});
    }
    return true;
}

bool FQuakeBotBlindFire::Choose(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,double Yaw,double MaxTurn,
    TConstArrayView<FPlace> Places,double MinDamage,FShot& Out,bool& bFound,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotBlindFire);
    Error.Reset(); bFound=false;
    if (Origin.ContainsNaN() || !FMath::IsFinite(MinDamage))
    { Error=TEXT("Invalid blind shot"); return false; }
    double Total=0.0;
    for (const FPlace& Place : Places) Total+=Place.Weight;
    if (Total<=0.0) return true;
    const FVector Launch=Origin+FVector(0,0,LaunchHeight);
    // A player's hull runs from 24 below its origin to 32 above: its centre is
    // 4 above, and the floor it stands on 24 below.
    const FVector Body=Origin+FVector(0,0,4);
    // At each place's feet or the floor under it, and round the likeliest
    // ones the floor or a wall a rocket can reach: a burst on a doorway's
    // floor reaches a body beside it that the rocket couldn't.
    TArray<FVector,TInlineAllocator<128>> Points;
    for (const FPlace& Place : Places)
    {
        Points.Add(Place.Origin-FVector(0,0,24)); Points.Add(Place.Origin-FVector(0,0,12));
    }
    TArray<int32,TInlineAllocator<32>> Likeliest;
    for (int32 Index=0; Index<Places.Num(); ++Index) Likeliest.Add(Index);
    Likeliest.Sort([&](int32 A,int32 B) { return Places[A].Weight>Places[B].Weight; });
    for (int32 Rank=0; Rank<FMath::Min(6,Likeliest.Num()); ++Rank)
        for (int32 Side=0; Side<8; ++Side)
        {
            const double Angle=Side*UE_PI/4.0;
            const FVector Round(FMath::Cos(Angle),FMath::Sin(Angle),0);
            for (const double Radius : {64.0,128.0})
            {
                Points.Add(Places[Likeliest[Rank]].Origin+Round*Radius-FVector(0,0,24));
                Points.Add(Places[Likeliest[Rank]].Origin+Round*Radius+FVector(0,0,8));
            }
        }
    double Best=MinDamage;
    for (const FVector& Point : Points)
        {
            const FVector Way=(Point-Launch).GetSafeNormal();
            if (Way.IsNearlyZero() || Way.SizeSquared2D()<1.e-6 ||
                FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw,FMath::RadiansToDegrees(FMath::Atan2(Way.Y,Way.X))))>MaxTurn) continue;
            // Its flight through the world and what's built in it, not
            // through the players a bot doesn't see.
            FQuakeCTraceResult Flight;
            if (!Trace.TraceLine(Launch,Launch+Way*4096.0,1,Entity,Flight,Error)) return false;
            if (Flight.bStartSolid || Flight.bAllSolid || Flight.Fraction>=1.f) continue;
            const FVector Burst=Flight.EndPosition-Way*8.0;
            if (FVector::Dist(Burst,Body)<SafeDistance) continue;
            int32 Contents=0;
            if (!Trace.PointContents(Flight.EndPosition,Contents,Error)) return false;
            if (Contents==ContentsSky) continue;
            double Damage=0.0;
            for (const FPlace& Place : Places)
            {
                const double Distance=FVector::Dist(Burst,Place.Origin+FVector(0,0,4));
                if (Distance>BlastRadius) continue;
                FQuakeCTraceResult Blast;
                if (!Trace.TraceLine(Burst,Place.Origin,1,Entity,Blast,Error)) return false;
                if (Blast.bStartSolid || Blast.bAllSolid || Blast.Fraction<1.f) continue;
                Damage+=Place.Weight*(BlastDamage-.5*Distance);
            }
            Damage/=Total;
            if (Damage<=Best) continue;
            Best=Damage; Out.Aim=Point; Out.Burst=Burst; Out.Damage=Damage; bFound=true;
        }
    return true;
}
