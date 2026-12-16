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
#include "QuakeBotWallSlide.h"
#include "QuakeCHullTrace.h"

namespace
{
    const FVector Mins(-16,-16,-24),Maxs(16,16,32),Step(0,0,18);
    // A wall met within this many degrees of square on is one the walk stalls
    // against: at full wish it slides at a fifth of running speed, and less
    // still at the slower approach to a teleporter.
    const double SquareOn=FMath::Cos(FMath::DegreesToRadians(15.0));
    // How far along a wall to look for its end, and how long to walk there.
    constexpr double Farthest=160.0;
    constexpr float LongestRound=1.5f;

    // The nearer end of the wall with inward normal In: the way along it and
    // the distance, walking on floor without leaving it, or false for none.
    // The walk goes as Quake's does, up a step or a ramp where the floor
    // rises, and the wall ends where the body goes in past it, on the floor
    // or a step up onto it. On dm6 the block at (960, -1350) rises from a
    // ramp, and its end, where the ramp comes within a step of its top, was
    // never found: the level look along it met the ramp.
    bool FindEnd(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,const FVector& In,const FVector& Lean,
        FVector& OutWay,double& OutDistance,bool& bFound,FString& Error)
    {
        bFound=false; OutDistance=Farthest+1.0;
        const FVector Left(-In.Y,In.X,0);
        // Moved from From by Move as the walk is: on the level, or a step up
        // where that is blocked. False for neither.
        const auto Walk=[&](const FVector& From,const FVector& Move,FVector& To,bool& bMoved)
        {
            FQuakeCTraceResult Level,Up,Over;
            bMoved=false;
            if (!Trace.TraceEntityHull(From,From+Move,Mins,Maxs,0,Entity,Level,Error)) return false;
            if (Level.Fraction>=1.f && !Level.bStartSolid) { To=Level.EndPosition; bMoved=true; return true; }
            if (!Trace.TraceEntityHull(From,From+Step,Mins,Maxs,0,Entity,Up,Error) ||
                !Trace.TraceEntityHull(Up.EndPosition,Up.EndPosition+Move,Mins,Maxs,0,Entity,Over,Error)) return false;
            if (Over.Fraction>=1.f && !Over.bStartSolid) { To=Over.EndPosition; bMoved=true; }
            return true;
        };
        for (const FVector& Side : {Left,-Left})
        {
            FVector From=Origin;
            for (double Distance=16.0; Distance<=Farthest && Distance<=OutDistance; Distance+=16.0)
            {
                FVector Above; bool bMoved=false;
                if (!Walk(From,Side*16.0,Above,bMoved)) return false;
                if (!bMoved) break;
                FQuakeCTraceResult Floor;
                if (!Trace.TraceEntityHull(Above,Above-FVector(0,0,Above.Z-From.Z+20.0),Mins,Maxs,0,Entity,Floor,Error)) return false;
                if (Floor.Fraction==1.f || Floor.bStartSolid) break;
                const FVector At=Floor.EndPosition;
                FVector Past;
                if (!Walk(At,In*24.0,Past,bMoved)) return false;
                if (bMoved)
                {
                    // Equal ends: go the way the wish already leans.
                    if (Distance<OutDistance || FVector::DotProduct(Side,Lean)>0.0)
                    { OutWay=Side; OutDistance=Distance; bFound=true; }
                    break;
                }
                From=At;
            }
        }
        return true;
    }
}

bool FQuakeBotWallSlide::Sweep(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,const FVector& Move,
    FQuakeCTraceResult& Out,FString& Error)
{
    // Quake's walk clips its move along a floor it runs into and goes on:
    // three bumps cover a ramp and the wall past it.
    FVector From=Origin,Left=Move;
    for (int32 Bump=0; ; ++Bump)
    {
        if (!Trace.TraceEntityHull(From,From+Left,Mins,Maxs,0,Entity,Out,Error)) return false;
        if (Bump==2 || Out.Fraction>=1.f || Out.bStartSolid || Out.bAllSolid || Out.PlaneNormal.Z<.7) return true;
        Left*=1.0-Out.Fraction;
        Left-=Out.PlaneNormal*FVector::DotProduct(Left,Out.PlaneNormal);
        From=Out.EndPosition;
        if (Left.SizeSquared()<.01) return true;
    }
}

bool FQuakeBotWallSlide::FRound::Update(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,double Speed,float Time,
    FVector& Wish,FVector& InOutWall,bool& bRounding,FString& Error)
{
    bRounding=false;
    const FVector Want=Wish.GetSafeNormal2D();
    if (Want.IsNearlyZero()) { Until=-1.f; return true; }
    if (Until>=0.f)
    {
        if (Time>Until || FVector::Dist2D(Origin,From)>Reach+48.0) Rest(Origin,Time);
        else
        {
            // Still going round while the way wanted runs into the same wall,
            // too high there to step up onto.
            const auto IntoWall=[&](const FQuakeCTraceResult& Hit)
            { return Hit.bStartSolid || (Hit.Fraction<1.f && FVector::DotProduct(Hit.PlaneNormal,Wall)>.95); };
            FQuakeCTraceResult Ahead,Up,Over;
            if (!Sweep(Trace,Entity,Origin,Want*32.0,Ahead,Error)) return false;
            bool bInto=!Ahead.bStartSolid && IntoWall(Ahead);
            if (bInto)
            {
                if (!Trace.TraceEntityHull(Origin,Origin+Step,Mins,Maxs,0,Entity,Up,Error) ||
                    !Sweep(Trace,Entity,Up.EndPosition,Want*32.0,Over,Error)) return false;
                bInto=IntoWall(Over);
            }
            if (bInto) { Wish=Way*FMath::Max(Wish.Size2D(),320.0); InOutWall=Wall; bRounding=true; return true; }
            Rest(Origin,Time);
        }
    }
    if (InOutWall.IsZero() || Speed>=100.0) return true;
    const FVector In=-FVector(InOutWall.X,InOutWall.Y,0).GetSafeNormal();
    if (FVector::DotProduct(In,Want)<SquareOn) return true;
    if (Time<RestUntil && FVector::DotProduct(InOutWall,RestWall)>.95 && FVector::Dist2D(Origin,RestAt)<192.0) return true;
    bool bFound=false; double Distance=0.0; FVector Side;
    if (!FindEnd(Trace,Entity,Origin,In,Want,Side,Distance,bFound,Error)) return false;
    Wall=InOutWall;
    if (!bFound) { Rest(Origin,Time); return true; }
    Way=Side; From=Origin; Reach=Distance; Until=Time+LongestRound;
    Wish=Way*FMath::Max(Wish.Size2D(),320.0); bRounding=true;
    return true;
}
