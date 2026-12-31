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

#include "QuakeBotStrafe.h"

class FQuakeCServer;
class FQuakeCHullTrace;

/** Strafe jumps along a straight stretch of a route, for a bot that plays as
 * Quake III's player. One jump at a time: each is flown ahead with that game's
 * own air control, and taken only where all of it is clear and it comes down
 * on dry floor beside the route with room left to stop. */
class FQuakeBotStrafeJump
{
public:
    // Whether to jump now, on the ground at Origin. Route holds the player's
    // centre at each point of the ordinary walk ahead, the nearest first.
    bool Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,const FVector& Velocity,
        TConstArrayView<FVector> Route,float Time,float Frame,float Skill,float Fondness,bool& bOutJump,FString& Error);
    // The way to press in the air. Knocked off its flight, it gives up.
    FVector Follow(const FVector& Origin,const FVector& Velocity,float Frame);
    // Down again. True if it was a jump that left the ground.
    bool Land(const FVector& Origin,float Time);
    void Stop() { bActive=false; }
    bool IsActive() const { return bActive; }
    const FVector& GetAim() const { return Aim; }
    const FVector& GetLanding() const { return Landing; }
    int32 GetRun() const { return Run; }	// jumps in a row
private:
    FQuakeBotStrafe Strafe;
    FVector Start=FVector::ZeroVector,Aim=FVector::ZeroVector,Landing=FVector::ZeroVector;
    FRandomStream Random;
    double Slack=0.0;
    float Launched=-1.f,Landed=-1.f,NextTry=0.f,WantUntil=-1.f;
    int32 Client=0,Run=0;
    bool bActive=false,bWants=false;
};
