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

/** Quake III's strafe jump. Its air control adds speed along the keys only
 * while the speed that way is under a run's (PM_Accelerate), so keys held at an
 * angle to the flight go on adding to it past a run, and turn it as they do.
 * Jumped again on the frame it lands, a player loses none to the floor. In
 * Quake II a landing puts off the next jump, and the floor takes it back. */
struct FQuakeBotStrafe
{
    static constexpr double Run=320.0,Jump=270.0;
    static constexpr double Swing=8.0*PI/180.0;	// how far past the way to go the flight turns before the other side
    // Past the best angle by this: short of it, by no more than the keys' and
    // the speed's own rounding, there's nothing gained at all.
    static constexpr double Margin=4.0*PI/180.0;
    static constexpr double Aside=64.0;	// how far from its line a flight may be
    static constexpr double Rise=40.0;	// and how far over or under its start it may land
    double Side=0.0;	// 1 to the left, -1 to the right

    // The way to press, of length 1, to go Toward with the most speed. Slack,
    // an angle, presses further round still, which gains less.
    FVector Wish(const FVector& Velocity,const FVector& Toward,double Dt,double Slack)
    {
        const double Speed=Velocity.Size2D(),Full=Run*(1.0-Dt);
        if (Speed<=Full || Speed<1.0) return Toward.GetSafeNormal2D();
        const double Off=FMath::Atan2(Velocity.X*Toward.Y-Velocity.Y*Toward.X,Velocity.X*Toward.X+Velocity.Y*Toward.Y);
        if (Side==0.0) Side=Off<0.0 ? -1.0 : 1.0;
        else if (Off*Side<-Swing) Side=-Side;
        const double Angle=Side*FMath::Min(FMath::Acos(Full/Speed)+Margin+Slack,1.4);
        const double X=Velocity.X/Speed,Y=Velocity.Y/Speed;
        return FVector(X*FMath::Cos(Angle)-Y*FMath::Sin(Angle),X*FMath::Sin(Angle)+Y*FMath::Cos(Angle),0);
    }
    // A frame of the flight in open air: how far it goes, and Velocity after.
    // With jump pressed the keys press for less than a run (PM_CmdScale) and
    // add nothing. Speeds are whole numbers (PM's snapping).
    static FVector Fly(FVector& Velocity,const FVector& Wish,double Dt,double Gravity,bool bJump)
    {
        if (!bJump) Velocity+=Wish*FMath::Clamp(Run-(Velocity.X*Wish.X+Velocity.Y*Wish.Y),0.0,Run*Dt);
        const double After=Velocity.Z-Gravity*Dt;
        const FVector Moved(Velocity.X*Dt,Velocity.Y*Dt,.5*(Velocity.Z+After)*Dt);
        Velocity=FVector(std::rint(Velocity.X),std::rint(Velocity.Y),std::rint(After));
        return Moved;
    }
    // Knocked off the flight from Start towards Aim: well beside it, past the
    // landing, or under both its ends. It starts under a landing uphill.
    static bool IsOffCourse(const FVector& Origin,const FVector& Start,const FVector& Aim,const FVector& Landing)
    {
        const FVector Way=(Aim-Start).GetSafeNormal2D(),Gone=Origin-Start;
        return FMath::Abs(Gone.Y*Way.X-Gone.X*Way.Y)>Aside+24.0 || Origin.Z<FMath::Min(Start.Z,Landing.Z)-32.0 ||
            (Origin.X-Landing.X)*Way.X+(Origin.Y-Landing.Y)*Way.Y>64.0;
    }
    // Whether a route from Before by Point to Next has Point behind it from
    // here: past it both the way it's come to and the way it's left.
    static bool IsPast(const FVector& Origin,const FVector& Before,const FVector& Point,const FVector& Next)
    {
        const FVector Past=Origin-Point,In=Point-Before,On=Next-Point;
        return Past.X*In.X+Past.Y*In.Y>=0.0 && Past.X*On.X+Past.Y*On.Y>=0.0;
    }
};

/** A strafe jump reckoned ahead, from the frame that leaves the floor. The
 * server moves a bot every frame, by whole milliseconds, but the bot decides
 * only so often (Bot_Frame), and what it pressed is held in between. */
struct FQuakeBotStrafeFlight
{
    static constexpr double Think=1.0/72.0-1e-6;
    FQuakeBotStrafe Strafe;
    FVector Place=FVector::ZeroVector,Velocity=FVector::ZeroVector,Keys=FVector::ZeroVector;
    double Elapsed=0.0,Thought=0.0;
    bool bJump=true;

    void Step(const FVector& Target,double Frame,double Gravity,double Slack)
    {
        if (Elapsed==0.0) { Keys=Strafe.Wish(Velocity,Target-Place,Frame,Slack); Velocity.Z=FQuakeBotStrafe::Jump; }
        else if (Elapsed-Thought>=Think) { Keys=Strafe.Wish(Velocity,Target-Place,Frame,Slack); Thought=Elapsed; bJump=false; }
        const double Before=Whole(Elapsed);
        Elapsed+=Frame;
        const double Dt=(Whole(Elapsed)-Before)*.001;
        if (Dt>0.0) Place+=FQuakeBotStrafe::Fly(Velocity,Keys,Dt,Gravity,bJump);
    }
    static double Whole(double Seconds) { return FMath::FloorToDouble(Seconds*1000.0+.01); }
};
