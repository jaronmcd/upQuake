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
#include "QuakeBotPressure.h"

FQuakeBotPressure::FLanding FQuakeBotPressure::Land(const FVector& Origin,const FVector& Velocity,double Gravity,FSweep Sweep)
{
    FLanding Out;
    if (Origin.ContainsNaN() || Velocity.ContainsNaN() || !FMath::IsFinite(Gravity) || Gravity<=0.0) return Out;
    // A tenth of a second of the arc is within two units of a line.
    constexpr double Step=.1;
    FVector At=Origin,Going=Velocity;
    double Time=0.0;
    for (int32 I=0; I<FMath::RoundToInt(Longest/Step); ++I)
    {
        const FVector Next=At+Going*Step-FVector(0,0,.5*Gravity*Step*Step);
        FVector Normal=FVector::ZeroVector;
        const double Met=Sweep(At,Next,Normal);
        if (!FMath::IsFinite(Met) || Normal.ContainsNaN()) return Out;
        if (Met>=1.0) { At=Next; Going.Z-=Gravity*Step; Time+=Step; continue; }
        const double Part=FMath::Max(Met,0.0);
        At=At+(Next-At)*Part; Going.Z-=Gravity*Step*Part; Time+=Step*Part;
        if (Normal.Z>=.7)
        {
            // Still rising off the floor it's leaving
            if (Going.Z>0.0) { At.Z+=.125; continue; }
            Out.bFound=true; Out.Origin=At; Out.Time=Time;
            return Out;
        }
        // Into a wall or a ceiling: on along it, and a little off it
        if (Normal.IsNearlyZero()) return Out;
        Going-=Normal*FMath::Min(0.0,FVector::DotProduct(Going,Normal));
        At+=Normal*.125;
    }
    return Out;
}

FQuakeBotPressure::EShot FQuakeBotPressure::Time(double Landing,double Flight)
{
    if (!FMath::IsFinite(Landing) || !FMath::IsFinite(Flight) || Landing<0.0 || Flight<0.0) return EShot::Ordinary;
    const double Wait=Landing-Flight;
    // Long after they've landed they'll have gone somewhere else.
    if (Wait>=Reload || Wait<-Late) return EShot::Ordinary;
    return Wait>.02 ? EShot::Wait : EShot::Catch;
}

bool FQuakeBotPressure::Pushes(const FVector& Shot,const FVector& Drop)
{ return FVector::DotProduct(Shot.GetSafeNormal2D(),Drop.GetSafeNormal2D())>.7; }

bool FQuakeBotPressure::Burst(const FVector& Origin,const FVector& Shot,const FVector& Drop,FVector& Out)
{
    const FVector Along=Shot.GetSafeNormal2D(),Way=Drop.GetSafeNormal2D();
    if (Origin.ContainsNaN() || Along.ContainsNaN() || Way.ContainsNaN() || Along.IsNearlyZero() || Way.IsNearlyZero()) return false;
    // With the drop between them, the burst would have to be behind the target.
    if (Pushes(Shot,Drop) || FVector::DotProduct(Along,Way)<-.4) return false;
    // Outside the body, which is 16 to a side, and close enough to keep most of the blast
    Out=Origin-Way*44.0-FVector(0,0,24);
    return true;
}
