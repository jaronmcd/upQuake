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
#include "QuakeBotStrafeJump.h"
#include "QuakeBotCombatMovement.h"
#include "QuakeCHullTrace.h"
#include "QuakeCServer.h"
#include "QuakeCvars.h"

static constexpr double Aside=FQuakeBotStrafe::Aside,Rise=FQuakeBotStrafe::Rise;
static constexpr double Stopping=64.0;	// the route left past a landing, to slow down or turn in

static double Along(const FVector& Point,const FVector& From,const FVector& Way) { return (Point.X-From.X)*Way.X+(Point.Y-From.Y)*Way.Y; }
static double Beside(const FVector& Point,const FVector& From,const FVector& Way) { return FMath::Abs((Point.Y-From.Y)*Way.X-(Point.X-From.X)*Way.Y); }

bool FQuakeBotStrafeJump::Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,const FVector& Velocity,
    TConstArrayView<FVector> Route,float Time,float Frame,float Skill,float Fondness,bool& bOutJump,FString& Error)
{
    bOutJump=false; Error.Reset();
    if (!Trace.IsOwnedBy(Server) || Entity<1 || Origin.ContainsNaN() || Velocity.ContainsNaN() || !FMath::IsFinite(Time) ||
        !FMath::IsFinite(Frame) || !FMath::IsFinite(Skill) || !FMath::IsFinite(Fondness))
    { Error=TEXT("Invalid strafe jump state"); return false; }
    if (Client!=Entity || Time<Landed || Time<Launched) { *this=FQuakeBotStrafeJump(); Client=Entity; Random.Initialize(7919*Entity+13); }
    const bool bAgain=Landed>=0.f && Time-Landed<.05f;
    if (!bAgain && Time<NextTry) return true;
    if (Time>=WantUntil)
    {
        // A beginner never does, a good player most of the time.
        bWants=Random.FRand()<.9f*Fondness*FMath::Clamp((Skill-1.f)/2.f,0.f,1.f);
        WantUntil=Time+Random.FRandRange(4.f,10.f);
    }
    // Refused, it's looked at again shortly, further on.
    NextTry=Time+.1f;
    const double Speed=Velocity.Size2D(),Gravity=FQuakeCvars::Get().GetFloat(TEXT("sv_gravity"),800.f);
    // From a run, or a landing's speed. One quicker than a run off the ground
    // has haste, whose jumps are longer than these.
    if (!bWants || Route.IsEmpty() || Speed<290.0 || Speed>(bAgain ? 700.0 : 345.0) || Gravity<400.0 || Gravity>1600.0) return true;

    // As far as the route keeps to one line, which may end part of the way to a point.
    TArray<FVector,TInlineAllocator<48>> Points; FVector Before=Origin;
    for (const FVector& Point : Route)
    {
        const int32 Pieces=FMath::Clamp(FMath::CeilToInt(FVector::Dist2D(Before,Point)/64.0),1,32);
        for (int32 I=1; I<=Pieces && Points.Num()<48; ++I) Points.Add(Before+(Point-Before)*(double(I)/Pieces));
        Before=Point;
    }
    FVector Way=FVector::ZeroVector; double Length=0.0; int32 Last=INDEX_NONE;
    for (int32 I=0; I<Points.Num(); ++I)
    {
        const FVector To=(Points[I]-Origin).GetSafeNormal2D();
        bool bStraight=FVector::Dist2D(Points[I],Origin)>Length;
        for (int32 J=0; J<I && bStraight; ++J) bStraight=Beside(Points[J],Origin,To)<=Aside;
        if (!bStraight) break;
        Way=To; Length=FVector::Dist2D(Points[I],Origin); Last=I;
    }
    // A run's jump alone goes 216 units.
    if (Last==INDEX_NONE || Length<216.0+Stopping || Velocity.X*Way.X+Velocity.Y*Way.Y<.8*Speed) return true;

    const double Dt=FMath::Clamp(double(Frame),.001,.05);
    FQuakeBotStrafeFlight Trial; if (bAgain) Trial.Strafe.Side=Strafe.Side;
    Trial.Place=Origin; Trial.Velocity=FVector(Velocity.X,Velocity.Y,0);
    const double Round=FMath::DegreesToRadians(6.0*FMath::Clamp(3.0-Skill,0.0,2.0));
    const auto [Mins,Maxs]=Trace.StandingHull();
    TArray<FVector,TInlineAllocator<48>> Path; Path.Add(Origin);
    FVector Swept=Origin,Down=FVector::ZeroVector;
    bool bDown=false; double Since=0.0;
    const FVector Target=Points[Last];
    while (Trial.Elapsed<1.0 && !bDown)
    {
        Trial.Step(Target,Dt,Gravity,Round);
        const FVector Place=Trial.Place;
        if ((Since+=Dt)<1.0/40.0) continue;
        Since=0.0;
        FQuakeCTraceResult Sweep,Floor; int32 Contents=0;
        if (!Trace.TraceEntityHull(Swept,Place,Mins,Maxs,0,Entity,Sweep,Error)) return false;
        if (Sweep.bStartSolid || Sweep.bAllSolid) return true;
        if (Sweep.Fraction<1.f)
        {
            if (Place.Z>=Swept.Z || Sweep.PlaneNormal.Z<.7) return true;
            bDown=true; Down=Sweep.EndPosition;
        }
        const FVector Point=bDown ? Down : Place;
        Swept=Point; Path.Add(Point);
        // Dry floor under all of it, near the height it left: knocked down, or
        // short, it's still on its way.
        if (Beside(Point,Origin,Way)>Aside || Along(Point,Origin,Way)>Length-Stopping) return true;
        if (!Trace.TraceEntityHull(Point,FVector(Point.X,Point.Y,FMath::Min(Point.Z,Origin.Z)-40.0),Mins,Maxs,0,Entity,Floor,Error)) return false;
        if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1.f || Floor.PlaneNormal.Z<.7) return true;
        if (!Trace.PointContents(Floor.EndPosition-FVector(0,0,23),Contents,Error)) return false;
        if (Contents!=-1) return true;
    }
    // At very high frame rates the speed's rounding can leave nothing gained.
    if (!bDown || FMath::Abs(Down.Z-Origin.Z)>Rise || Trial.Velocity.Size2D()<=Speed) return true;
    // On the route's own floor, not one over or under it, and with more ahead.
    const double At=Along(Down,Origin,Way); FVector From=Origin,To=Target;
    for (int32 I=0; I<=Last; ++I)
    {
        To=Points[I];
        if (Along(To,Origin,Way)>=At) break;
        From=To;
    }
    const double Leg=Along(To,From,Way);
    const double Height=From.Z+(To.Z-From.Z)*(Leg>1.0 ? FMath::Clamp((At-Along(From,Origin,Way))/Leg,0.0,1.0) : 1.0);
    if (FMath::Abs(Down.Z-Height)>40.0) return true;
    FQuakeCTraceResult Next,Under;
    const FVector Beyond=Down+Way*64.0+FVector(0,0,18);
    if (!Trace.TraceEntityHull(Down+FVector(0,0,18),Beyond,Mins,Maxs,0,Entity,Next,Error) ||
        !Trace.TraceEntityHull(Beyond,Beyond-FVector(0,0,58),Mins,Maxs,0,Entity,Under,Error)) return false;
    if (Next.bStartSolid || Next.Fraction<1.f || Under.bStartSolid || Under.Fraction>=1.f) return true;
    bool bClear=false;
    if (!FQuakeBotCombatMovement::ClearOfHazards(Server,Trace,Entity,Path,bClear,Error)) return false;
    if (!bClear) return true;

    Run=bAgain ? Run+1 : 1;
    if (!bAgain) Strafe.Side=0.0;
    Start=Origin; Aim=Target; Landing=Down; Slack=Round; Launched=Time; bActive=bOutJump=true;
    return true;
}

FVector FQuakeBotStrafeJump::Follow(const FVector& Origin,const FVector& Velocity,float Frame)
{
    if (FQuakeBotStrafe::IsOffCourse(Origin,Start,Aim,Landing)) bActive=false;
    return Strafe.Wish(Velocity,Aim-Origin,FMath::Clamp(double(Frame),.001,.05),Slack);
}

bool FQuakeBotStrafeJump::Land(const FVector& Origin,float Time)
{
    bActive=false;
    // Still where it was: the jump didn't take, and won't for now.
    if (Time-Launched<.1f) { NextTry=Time+1.f; return false; }
    Landed=Time;
    return true;
}
