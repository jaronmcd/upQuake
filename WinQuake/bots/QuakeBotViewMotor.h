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

struct FQuakeCPlayerCommand;

// Dampen ordinary look intent independently of the already-verified walk.
class FQuakeBotViewMotor
{
public:
    void Reset();
    // HoldBand is how far the intent may drift from a resting view before the
    // view moves to it, in degrees. Zero follows the intent continuously.
    bool Update(const FVector& Current,const FVector& Desired,float Time,float Delta,float MaxRate,float Acceleration,
        FVector& Out,FString& Error,float HoldBand=0.f);
    // The pitch a person's view rests at away from a fight: down at the floor
    // Distance ahead and Drop below the eye, with the player's own habit, a
    // slow wander and, falling at FallSpeed, further down.
    static double RestingPitch(int32 Entity,float Time,double Drop,double Distance,double FallSpeed);
    // Match the roll computed before native movement from the previous body.
    static double PredictBodyRoll(const FVector& BodyAngles,const FVector& Velocity,double RollSpeed,double RollAngle);
    // Preserve native dry wish (including body pitch/roll) while changing the view.
    // Native movement caps total wish speed, rather than each rotated axis.
    static void Reorient(FQuakeCPlayerCommand& Command,const FVector& NewView,double BodyRollDegrees=0.0);
private:
    FVector Ideal=FVector::ZeroVector,Velocity=FVector::ZeroVector,LastOutput=FVector::ZeroVector;
    float LastTime=-1.f;
    bool bResting=true;
};
