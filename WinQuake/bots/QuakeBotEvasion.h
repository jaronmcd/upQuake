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

/** Which way to run from everything coming at once. Each missile is carried on
 * as it's going, each way to run is weighed by what all of them together would
 * do, and stepping out of one's way into another's is no escape. */
struct FQuakeBotEvasion
{
    static constexpr double Horizon=.8;
    struct FMissile
    {
        FVector Position=FVector::ZeroVector,Velocity=FVector::ZeroVector;
        double Gravity=0.0;
        double Stops=Horizon*2.0;   // when it meets the world
        double Damage=0.0,Splash=0.0,Radius=0.0;
        bool bBounces=false;        // and may burst at any time
    };
    // What they'd do to someone at Origin going at Velocity who wishes to go at Wish
    static double Harm(const FVector& Origin,const FVector& Velocity,const FVector& Wish,TConstArrayView<FMissile> Missiles);
    // The best way to run, or none where it's hardly better than what it was
    // about to do, Wish. Last is the way it's dodging already; Safe is whether
    // it can run there.
    static FVector Choose(const FVector& Origin,const FVector& Velocity,const FVector& Wish,const FVector& Last,double Speed,
        TConstArrayView<FMissile> Missiles,TFunctionRef<bool(const FVector& Way)> Safe);
};
