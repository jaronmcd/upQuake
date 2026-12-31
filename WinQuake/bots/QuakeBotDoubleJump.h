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

/** Quake II's double jump. A step met on the way up, no faster than 180, is
 * ground for a moment (PM_CatagorizePosition), and a jump from there adds its
 * 270 to the speed still going up (PM_CheckJump). It reaches ledges far over
 * one from the floor. What a player presses for one, and id's own movement run
 * ahead under that. */
class FQuakeBotDoubleJump
{
public:
    // Settle at Runup, run at Step, jump on crossing Takeoff, again off the
    // step, and come down at End. Players' centres.
    struct FPlan { FVector Runup=FVector::ZeroVector,Takeoff=FVector::ZeroVector,Step=FVector::ZeroVector,End=FVector::ZeroVector; };
    enum class EStage : uint8 { Running,Rising,Again,Landed,Missed };
    struct FKeys { FVector Wish=FVector::ZeroVector; bool bJump=false; };

    void Begin(const FPlan& InPlan) { *this=FQuakeBotDoubleJump(); Plan=InPlan; }
    // Once a decision, from where the last one left it.
    FKeys Press(const FVector& Origin,const FVector& Velocity,bool bGrounded);
    EStage GetStage() const { return Stage; }
    const FPlan& GetPlan() const { return Plan; }

    struct FHit { float Fraction=1.f; bool bStartSolid=false,bAllSolid=false; FVector End=FVector::ZeroVector,Normal=FVector::ZeroVector; };
    struct FWorld
    {
        TFunction<bool(const FVector& Start,const FVector& End,const FVector& Mins,const FVector& Maxs,FHit& Out)> Sweep;
        TFunction<bool(const FVector& Point,bool& bEmpty)> Open;	// false in solids and liquids
    };
    // Through id's movement at Frame seconds a server frame, decided no more
    // than 72 times a second. bLands: down on End's floor and up to it. False
    // if the world couldn't be asked.
    static bool Fly(const FWorld& World,const FPlan& Plan,const FVector& From,float Frame,bool& bLands,FBox* OutBounds=nullptr);
    // At every rate and from every place about the run-up it may be done from.
    static bool Check(const FWorld& World,const FPlan& Plan,bool& bLands,FBox& OutBounds,int32& Runs);
private:
    FPlan Plan;
    EStage Stage=EStage::Running;
    double Before=0.0;
    int32 Decisions=0,Stood=0;	// since the first jump; on the ground, one after another
};
