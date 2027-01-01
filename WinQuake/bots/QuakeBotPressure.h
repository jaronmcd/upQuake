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

/** Where a fight can be won by position. Someone in the air comes down in a
 * place that can be worked out, and can hardly turn till then in Quake II and
 * III: a rocket that gets there as they do can't be stepped away from. And a
 * blast throws its target straight away from the burst, so beside a drop that
 * kills, one on the far side of them from it does more than its damage. */
struct FQuakeBotPressure
{
    // The clear fraction of a standing body's way From to To, and what it met.
    using FSweep=TFunctionRef<double(const FVector& From,const FVector& To,FVector& Normal)>;

    struct FLanding { bool bFound=false; FVector Origin=FVector::ZeroVector; double Time=0.0; };
    // Where a player falling freely comes down on a floor, and when: along
    // its arc, off walls and ceilings as it meets them, as far as a jump
    // pad's flight.
    static constexpr double Longest=3.0;
    static FLanding Land(const FVector& Origin,const FVector& Velocity,double Gravity,FSweep Sweep);

    enum class EShot : uint8 { Ordinary,Wait,Catch };
    // What to do with a rocket that takes Flight seconds to where they land
    // Landing seconds from now. One that can be had back before then is fired
    // at them in the air; one that would get there first is kept a moment.
    static constexpr double Reload=.85,Late=.25;
    static EShot Time(double Landing,double Flight);

    // How far off a deadly drop matters: as far as a near miss throws them.
    static constexpr double Reach=112.0;
    // Where to burst a rocket fired along Shot at someone standing at Origin,
    // to throw them the way Drop: on the floor beside them, away from it. False
    // where the shot itself pushes them that way, or can't get round them.
    static bool Burst(const FVector& Origin,const FVector& Shot,const FVector& Drop,FVector& Out);
    // Whether what hits them from Shot pushes them over Drop.
    static bool Pushes(const FVector& Shot,const FVector& Drop);
};
