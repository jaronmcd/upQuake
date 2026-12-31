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
#include "QuakeCUserMove.h"
#include "QuakeCHullTrace.h"

/** How each game's own code lifts a swimmer out of the water: a wall ahead of
 * the waist, with open air over it. QuakeC's PlayerPreThink looks along two
 * lines; Quake II's PM_CheckSpecialMovement and Quake III's PM_CheckWaterJump
 * ask what is at two points, lower down, and throw the player higher. */
struct FQuakeBotWaterJump
{
    double Reach;		// how far ahead it looks
    double Low,High;	// and how far over the origin: solid at one, open at the other
    double Forward,Up;	// the speed it gives
    double Hold;		// how far under its standing height on the floor a swimmer should wait for it
    double Waist;		// where the water has to come up to
    double Before,After;	// how fast it slows, as each frame begins and once it has moved
    bool bPoints;		// asks at two points, not along two lines, and throws without control until the fall

    static FQuakeBotWaterJump Get(int32 Game)
    {
        // The lip is Hold-24 over the origin: between Low and High, midway
        // enough that neither a slow frame nor the surface's bob leaves it out
        // (tests/bot_swim.cpp: 44, Quake's, misses one climb in fifty here).
        // Quake III's gravity counts twice in the throw: in the move, half as
        // it begins, and all of it again after (PM_WaterJumpMove).
        if (Game==2) return {30.0,4.0,20.0,50.0,350.0,37.0,-1.0,800.0,0.0,true};
        if (Game==3) return {30.0,4.0,20.0,200.0,350.0,37.0,1.0,400.0,1200.0,true};
        return {24.0,8.0,32.0,50.0,225.0,44.0,4.0,0.0,0.0,false};
    }
    // The furthest a bank can be over the water: the waist wet, and open air
    // over the bank.
    double Highest() const { return High-Waist; }

    // The input that takes a swimmer to a standing place, as
    // FQuakeBotWalkProbe::SwimMove tells it.
    void Steer(const FVector& Origin,const FVector& Target,int32 WaterLevel,bool bDryTarget,float& Ahead,float& Rising) const
    {
        Ahead=320.f; Rising=0.f;
        if (WaterLevel<2) return;
        const double Height=Target.Z-Origin.Z;
        if (bDryTarget && Height>0.0)
        {
            // Held without the dead band below: coming up into one from beneath
            // would stop the waist anywhere up to the lip, where the jump misses.
            const double Rise=Height-Hold;
            Rising=static_cast<float>(FMath::Clamp(Rise*6.0,-200.0,200.0));
            if (Rise>24.0 && FVector::Dist2D(Origin,Target)<=96.0) Ahead=0.f;
            return;
        }
        if (FMath::Abs(Height)>12.0) Rising=static_cast<float>(FMath::Clamp(Height*6.0,-200.0,200.0));
    }
    static FQuakeBotWaterJump Get() { return Get(FQuakeCUserMove::GetGame()); }

    // Line (A, B, Out, Error) sweeps a point, and Contents (At, Out, Error)
    // tells what is somewhere; both in Quake's terms. Way is level and of
    // length 1. Launch is the speed over the ground it would leave with.
    template<typename FLine,typename FContents>
    bool Check(const FVector& Origin,const FVector& Way,FLine&& Line,FContents&& Contents,bool& bJumps,FVector& Launch,FString& Error) const
    {
        bJumps=false; Launch=Way*Forward;
        const FVector Waist=Origin+FVector(0,0,Low),Eyes=Origin+FVector(0,0,High);
        if (bPoints)
        {
            int32 At=0;
            if (!Contents(Waist+Way*Reach,At,Error)) return false;
            if (At!=-2) return true;
            if (!Contents(Eyes+Way*Reach,At,Error)) return false;
            bJumps=At==-1; return true;
        }
        FQuakeCTraceResult Hit,Over;
        if (!Line(Waist,Waist+Way*Reach,Hit,Error)) return false;
        if (Hit.Fraction>=1.f) return true;
        if (!Line(Eyes,Eyes+Way*Reach,Over,Error)) return false;
        bJumps=Over.Fraction>=1.f && !Over.bStartSolid && !Over.bAllSolid;
        Launch=Hit.PlaneNormal*-Forward; return true;
    }
};
