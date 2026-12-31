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
#include "QuakeBotArms.h"

/** Time-based, acceleration-limited aim for the experimental bot controller. */
class FQuakeBotAim
{
public:
    void Seed(int32 Entity) { Hand.Initialize(211*Entity+17); }
    void LoseTarget();
    // Horizontal angular velocity in degrees/s from visible relative motion.
    static double BeamYaw(const FVector& Direction,const FVector& RelativeVelocity,float Skill,float Weave);
    // Predict a constant-velocity intercept, limited to one second. Invalid or
    // unreachable intercepts fall back to the target's current position.
    static FVector PredictTarget(const FVector& Origin,const FVector& Target,const FVector& Velocity,double ProjectileSpeed);
    // The same for a target off the ground, which falls as it goes: along
    // its arc under Gravity, to where the line its feet take from now (Clear,
    // the clear fraction of a line from From to To) first meets the world.
    // A player at a jump's top falls 100 units in the half second a rocket
    // takes to cross 500.
    static FVector PredictFalling(const FVector& Origin,const FVector& Target,const FVector& Velocity,double Gravity,
        double ProjectileSpeed,TFunctionRef<double(const FVector& From,const FVector& To)> Clear);
    // Where a rocket goes: low on a target standing on the ground, so a near
    // miss still bursts at its feet. Thresh's Quake Bible says the closer to
    // the feet the more damage, and the archive's players aim a median 14 units
    // above them. Of that point, the body's centre and the eye, the first the
    // shooter has a clear line to; with bGrounded false, the body first.
    // Origin is the target's predicted origin, Eye where its eye would be.
    static constexpr double RocketFeetHeight=12.0;
    static FVector RocketAimPoint(const FVector& Origin,const FVector& Eye,bool bGrounded,TFunctionRef<bool(const FVector&)> Clear);
    // W_FireGrenade throws from the shooter's origin at 600 along its view and 200 up it: 632
    // units a second, 18.4 degrees above where it looks, for gravity to bring down. It bounces
    // off the world, and bursts on the first body it touches or where its fuse runs out.
    // The other games' leave as their FThrow has it, from its Height above there.
    using FThrow=FQuakeBotArms::FThrow;
    struct FLob { double Pitch=0,Yaw=0,Time=0; FVector Target=FVector::ZeroVector; };
    // The view, Quake's pitch with down positive, whose lower arc takes a grenade from Origin
    // through Target, within Quake's 70 degrees up and 80 down; Time is when it gets there.
    static bool Lob(const FVector& Origin,const FVector& Target,double Gravity,FLob& Out,const FThrow& Throw={});
    // The same, through where a target moving over the ground at Velocity will be by then.
    static bool LeadLob(const FVector& Origin,const FVector& Target,const FVector& Velocity,double Gravity,FLob& Out,const FThrow& Throw={});
    // Where a grenade thrown with the view Pitch and Yaw is, Time after it left Origin.
    static FVector LobPosition(const FVector& Origin,double Pitch,double Yaw,double Gravity,double Time,const FThrow& Throw={});
    // Skill 0..3, finite times and angles. Returns an aim direction and
    // whether reaction time has elapsed and the target is within tolerance:
    // Window degrees, where one shot has to count, or the Weapon's own.
    // Tracking a beam can match a visible target's angular speed in degrees/s.
    bool Update(int32 Target,const FVector& CurrentView,const FVector& Desired,float Time,float Delta,float Skill,
        FVector& OutView,bool& bReady,FString& Error,uint32 Weapon=0,double Window=0.0,double TrackYaw=0.0);
private:
    int32 TargetEntity=INDEX_NONE;
    FRandomStream Hand;
    float Acquired=0.f,Reaction=0.f,NextCorrection=0.f;
    FVector Bias=FVector::ZeroVector;
    FVector View=FVector::ZeroVector;
    FVector Speed=FVector::ZeroVector;
};
