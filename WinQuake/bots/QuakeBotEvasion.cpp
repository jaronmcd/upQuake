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
#include "QuakeBotEvasion.h"

namespace
{
    // From a standing body's sides to At, its origin 24 above its feet
    double Gap(const FVector& Body,const FVector& At)
    {
        const double X=FMath::Max(0.0,FMath::Abs(At.X-Body.X)-16.0),Y=FMath::Max(0.0,FMath::Abs(At.Y-Body.Y)-16.0);
        const double Up=At.Z-Body.Z,Z=FMath::Max3(0.0,Up-32.0,-24.0-Up);
        return FMath::Sqrt(X*X+Y*Y+Z*Z);
    }
}

double FQuakeBotEvasion::Harm(const FVector& Origin,const FVector& Velocity,const FVector& Wish,TConstArrayView<FMissile> Missiles)
{
    // A player takes about this long to change which way they run.
    constexpr double Turn=.12,Step=.04;
    const auto Body=[&](double Time) {
        const double Lag=Turn*(1.0-FMath::Exp(-Time/Turn));
        return Origin+FVector(Velocity.X,Velocity.Y,0)*Lag+FVector(Wish.X,Wish.Y,0)*(Time-Lag);
    };
    double Total=0.0;
    for (const FMissile& M : Missiles)
    {
        const auto At=[&](double Time) { return M.Position+M.Velocity*Time-FVector(0,0,.5*M.Gravity*Time*Time); };
        const double End=FMath::Min(Horizon,M.Stops);
        double Closest=Gap(Origin,M.Position);
        FVector From=Origin-M.Position;
        for (double Time=0.0; Time<End-1.e-6; )
        {
            const double Next=FMath::Min(End,Time+Step);
            // Nearest where the two pass, not only where a step ends
            const FVector To=Body(Next)-At(Next),Way=To-From;
            const double Part=Way.SizeSquared()>1.e-6 ? FMath::Clamp(-FVector::DotProduct(From,Way)/Way.SizeSquared(),0.0,1.0) : 1.0;
            Closest=FMath::Min(Closest,Gap(From+Way*Part,FVector::ZeroVector));
            From=To; Time=Next;
        }
        // Neither will go quite as foreseen, so a near miss is still a risk.
        double Worst=M.Damage*FMath::Max(0.0,1.0-Closest/40.0);
        const double Radius=FMath::Min(M.Radius,250.0);
        if (Radius>0.0)
        {
            if (M.Stops<=Horizon) Worst=FMath::Max(Worst,M.Splash*FMath::Max(0.0,1.0-Gap(Body(M.Stops),At(M.Stops))/Radius));
            if (M.bBounces) Worst=FMath::Max(Worst,.6*M.Splash*FMath::Max(0.0,1.0-Gap(Body(End),At(End))/Radius));
        }
        Total+=Worst;
    }
    return Total;
}

FVector FQuakeBotEvasion::Choose(const FVector& Origin,const FVector& Velocity,const FVector& Wish,const FVector& Last,double Speed,
    TConstArrayView<FMissile> Missiles,TFunctionRef<bool(const FVector& Way)> Safe)
{
    if (Missiles.IsEmpty()) return FVector::ZeroVector;
    // In a fight that changes from moment to moment, so what would happen if
    // it came to a stop counts for something too.
    const double Going=FMath::Max(Harm(Origin,Velocity,Wish,Missiles),.7*Harm(Origin,Velocity,FVector::ZeroVector,Missiles));
    if (Going<5.0) return FVector::ZeroVector;
    FVector Along=Missiles[0].Velocity.GetSafeNormal2D();
    if (Along.IsNearlyZero()) Along=FVector(1,0,0);
    const FVector Side(Along.Y,-Along.X,0);
    struct FWay { FVector Way; double Harm,Cost; };
    TArray<FWay> Ways;
    for (int32 I=0; I<8; ++I)
    {
        const double Angle=I*UE_DOUBLE_PI/4.0;
        const FVector Way=Side*FMath::Cos(Angle)+Along*FMath::Sin(Angle);
        const double Hurt=Harm(Origin,Velocity,Way*Speed,Missiles);
        // Keep to a way once it's taken, and to where it was going if that's as good.
        Ways.Add({Way,Hurt,Hurt-6.0*FVector::DotProduct(Way,Last)-FVector::DotProduct(Way,Velocity+Wish)*.005});
    }
    Ways.Sort([](const FWay& A,const FWay& B) { return A.Cost<B.Cost; });
    for (const FWay& One : Ways)
        if (One.Harm<Going-FMath::Max(4.0,Going*.15) && Safe(One.Way)) return One.Way;
    return FVector::ZeroVector;
}
