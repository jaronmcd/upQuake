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

#include "QuakeBotStyle.h"

// A PD servo on the horizontal wish velocity, in world coordinates so that
// looking around doesn't turn the previous command. Only consecutive ordinary
// walks share state. Stops, skipped decisions and special moves cut the history.
struct FQuakeBotSteering
{
    FVector Wish=FVector::ZeroVector,Rate=FVector::ZeroVector;
    uint32 LastFrame=0;
    int32 LastGame=INDEX_NONE;

    // Compare requested and filtered reversals over the same walks. Ignore
    // weak commands crossing zero, but remember the last strong one for 100 ms.
    struct FTurns
    {
        FVector Heading=FVector::ZeroVector;
        double Age=0.;
        int32 Count=0;

        void Observe(const FVector& Move,double Dt)
        {
            Age+=Dt;
            if (Move.SizeSquared2D()<100.*100.) return;
            const FVector Next=Move.GetSafeNormal2D();
            if (Age<=.1 && FVector::DotProduct(Heading,Next)<-.5) ++Count;
            Heading=Next;
            Age=0.;
        }
    };
    FTurns Requested,Filtered;

    // Damage feedback includes armor hits. Accumulate only fresh damage,
    // even while a dodge or recovery owns the command. A new life starts calm.
    float Panic=0.f, Peak=0.f, LastHit=0.f;

    void UpdatePanic(const FQuakeBotStyle& Style,float Time,float NewDamage,bool bClear)
    {
        if (bClear)
        {
            Panic=Peak=0.f;
            return;
        }
        Panic=Peak*FMath::Clamp(1.f-(Time-LastHit)/(3.f-Style.PanicRecovery),0.f,1.f);
        if (NewDamage>0.f)
        {
            LastHit=Time;
            Peak=Panic=FMath::Min(1.f,Panic+NewDamage/(50.f+50.f*Style.Composure));
        }
    }

    void Reset() { LastGame=INDEX_NONE; }

    FVector Step(const FVector& Target,const FVector& Velocity,const FQuakeBotStyle& Style,
        int32 Game,uint32 Frame,double Dt)
    {
        const double Speed=Target.Size2D();
        if (Speed<100. || Dt<=0. || Dt>.1)
        {
            Reset();
            return Target;
        }
        const bool bStart=Game!=LastGame || Frame!=LastFrame+1;
        LastFrame=Frame;
        LastGame=Game;
        if (bStart)
        {
            Rate=FVector::ZeroVector;
            Requested.Heading=Filtered.Heading=Target.GetSafeNormal2D();
            Requested.Age=Filtered.Age=0.;
            Wish=Target;
            return Wish;
        }

        // Correct a little of the actual drift across the requested line.
        // Limit the correction so a knockback cannot dominate the walk.
        const FVector Side(-Target.Y/Speed,Target.X/Speed,0.);
        const double Drift=FMath::Clamp(FVector::DotProduct(Velocity,Side),-Speed,Speed);
        const FVector Goal=Target-Side*(Drift*.12);
        const double Omega=(Game==2 ? 36. : Game==3 ? 42. : 39.)*(.85+.3*Style.SteeringResponse)*(1.+.45*Panic);
        const double Kp=Omega*Omega, Kd=2.*Omega*(.85+.3*Style.SteeringDamping)*(1.+.15*Panic);
        // Implicit Euler stays stable even at the longer bot think intervals.
        Rate=(Rate+(Goal-Wish)*(Dt*Kp))/(1.+Dt*Kd+Dt*Dt*Kp);
        Wish+=Rate*Dt;
        const double Length=Wish.Size2D();
        if (Length>Speed) Wish=Wish*(Speed/Length);
        Requested.Observe(Target,Dt);
        Filtered.Observe(Wish,Dt);
        return Wish;
    }
};
