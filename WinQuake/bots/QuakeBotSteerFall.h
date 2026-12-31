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

// Air control in a fall to Landing: along the difference between the velocity
// that gets there and the one it has. Pushing straight at the landing at speed
// would do nothing.
inline FVector QuakeBotSteerFall(const FVector& Origin,const FVector& Velocity,const FVector& Landing,double Gravity,bool bFlight)
{
    const FVector Flat(Landing.X-Origin.X,Landing.Y-Origin.Y,0);
    const double Under=Velocity.Z*Velocity.Z+2.0*Gravity*(Origin.Z-Landing.Z);
    if (Gravity<=0.0 || Under<0.0) return Flat.GetSafeNormal2D()*320.0;	// it won't get up there: as near as it can
    const double Seconds=(Velocity.Z+FMath::Sqrt(Under))/Gravity;
    const FVector Miss=Flat/FMath::Max(Seconds,.05)-FVector(Velocity.X,Velocity.Y,0);
    if (Miss.SizeSquared2D()<=8.0*8.0) return FVector::ZeroVector;
    // Quake's takes hold so fast that a full push would go past it in a frame.
    return Miss.GetSafeNormal2D()*(bFlight ? 320.0 : FMath::Min(320.0,Miss.Size2D()*3.0));
}
