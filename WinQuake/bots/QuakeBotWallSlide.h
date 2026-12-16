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

class FQuakeCHullTrace;
struct FQuakeCTraceResult;

/** Quake's walk slows a player who slides along a wall while facing into it:
 * each frame the slide keeps only 1+d of its speed, d being how squarely the
 * view meets the wall less one half, so facing straight in halves it. A
 * player pressed against a wall on the way somewhere looks along it and runs
 * on. These choose such a view; the move beneath it is the caller's. */
struct FQuakeBotWallSlide
{
    // The slowing starts once the view is within sixty degrees of looking
    // straight into the wall; ten more keep a view near that edge clear.
    static constexpr double ClearAngle=70.0;
    // Wanted views aim along the wall, so a view resting near one still clears it.
    static constexpr double AlongAngle=90.0;

    // Yaw unchanged if it is at least Angle from looking into Normal's wall;
    // otherwise turned to Angle, on the side the wish slides toward.
    static double Clear(double Yaw,const FVector& Normal,const FVector& Wish,double Angle=ClearAngle)
    {
        const FVector2D In=-FVector2D(Normal.X,Normal.Y).GetSafeNormal();
        if (In.IsNearlyZero()) return Yaw;
        const double InYaw=FMath::RadiansToDegrees(FMath::Atan2(In.Y,In.X));
        const double Off=FMath::FindDeltaAngleDegrees(InYaw,Yaw);
        if (FMath::Abs(Off)>=Angle) return Yaw;
        // The wish's part along the wall says which way the slide goes; a wish
        // straight into it keeps the view on the side it is already turned to.
        const FVector2D Way=FVector2D(Wish.X,Wish.Y).GetSafeNormal();
        const double Side=In.X*Way.Y-In.Y*Way.X;
        const double Turn=FMath::Abs(Side)>.02 ? (Side>0.0 ? 1.0 : -1.0) : (Off<0.0 ? -1.0 : 1.0);
        return FMath::UnwindDegrees(InYaw+Turn*Angle);
    }

    /** The hull swept from Origin along Move as Quake's walk goes, up a floor
     * it runs into, a ramp say, not stopped there. Out is the last sweep's:
     * clear, or hitting what the walk meets past any floor. */
    static bool Sweep(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,const FVector& Move,
        FQuakeCTraceResult& Out,FString& Error);

    /** Pressed square against a wall, a walk hardly slides at all: Quake's
     * ground friction outweighs the little of the wish that runs along it,
     * and the bot walks in place. A player walks round the nearer end. */
    class FRound
    {
    public:
        // Wish is the world move wanted and Wall the wall it presses into (zero
        // for none). Going round, Wish turns along the wall toward its nearer
        // end, Wall stays that wall, and bRounding is set. It lets go once the
        // way wanted no longer runs into the wall, or after a try that failed;
        // either way that wall is left alone for a while, so a way that only
        // leads back to it is given up by the route rather than walked forever.
        bool Update(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,double Speed,float Time,
            FVector& Wish,FVector& Wall,bool& bRounding,FString& Error);
        void Reset() { Until=-1.f; }
    private:
        void Rest(const FVector& Origin,float Time) { RestWall=Wall; RestAt=Origin; RestUntil=Time+3.f; Until=-1.f; }
        FVector Wall=FVector::ZeroVector,Way=FVector::ZeroVector,From=FVector::ZeroVector;
        FVector RestWall=FVector::ZeroVector,RestAt=FVector::ZeroVector;
        double Reach=0.0;
        float Until=-1.f,RestUntil=-1.f;
    };
};
