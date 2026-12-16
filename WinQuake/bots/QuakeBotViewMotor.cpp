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
#include "QuakeBotViewMotor.h"
#include "QuakeCPlayerInput.h"

void FQuakeBotViewMotor::Reset()
{
    Ideal=Velocity=LastOutput=FVector::ZeroVector; LastTime=-1.f; bResting=true;
}

bool FQuakeBotViewMotor::Update(const FVector& Current,const FVector& Desired,float Time,float Delta,float MaxRate,
    float Acceleration,FVector& Out,FString& Error,float HoldBand)
{
    Error.Reset(); Out=Current;
    if (Current.ContainsNaN() || Desired.ContainsNaN() || !FMath::IsFinite(Time) || !FMath::IsFinite(Delta) || Delta<0.f ||
        !FMath::IsFinite(MaxRate) || MaxRate<=0.f || !FMath::IsFinite(Acceleration) || Acceleration<=0.f)
    { Reset(); Error=TEXT("Invalid bot view smoothing context"); return false; }
    const bool bExternalTurn=FMath::Abs(FMath::FindDeltaAngleDegrees(LastOutput.Y,Current.Y))>30.0 ||
        FMath::Abs(FMath::FindDeltaAngleDegrees(LastOutput.X,Current.X))>30.0;
    if (LastTime<0.f || Time<LastTime || Time-LastTime>.25f || bExternalTurn)
    { Ideal=Current; Velocity=FVector::ZeroVector; bResting=true; }
    const double Step=FMath::Min(double(Delta),.1);
    const double Blend=1.0-FMath::Exp(-Step/.065);
    for (int32 Axis=0; Axis<2; ++Axis)
        Ideal[Axis]=FMath::UnwindDegrees(Ideal[Axis]+FMath::FindDeltaAngleDegrees(Ideal[Axis],Desired[Axis])*Blend);
    if (HoldBand>0.f)
    {
        // A person does not steer with their eyes. In 48 recorded expert
        // matches the view sat at rest, turning under 20 degrees a second,
        // for 58% of the time while the direction of travel beneath it kept
        // changing, and moved in short flicks of a median 22 degrees between
        // rests. A view that follows every drift of the intent never rests
        // at all: a bot's turned at a median of 57 degrees a second against
        // a person's 10. So leave a resting view where it is until the
        // intent has drifted out of the band, then turn to it and rest
        // again. The feet are reoriented beneath the view either way.
        const double Off=FMath::Max(FMath::Abs(FMath::FindDeltaAngleDegrees(Current.Y,Ideal.Y)),
            FMath::Abs(FMath::FindDeltaAngleDegrees(Current.X,Ideal.X)));
        if (bResting) bResting=Off<=HoldBand;
        else bResting=Off<=HoldBand*.3 && FMath::Max(FMath::Abs(Velocity.X),FMath::Abs(Velocity.Y))<=45.0;
        if (bResting)
        { Velocity=FVector::ZeroVector; Out.Z=Desired.Z; LastOutput=Out; LastTime=Time; return true; }
    }
    for (int32 Axis=0; Axis<2; ++Axis)
    {
        const double Difference=FMath::FindDeltaAngleDegrees(Current[Axis],Ideal[Axis]);
        const double Wanted=FMath::Clamp(Difference*10.0,-double(MaxRate),double(MaxRate));
        Velocity[Axis]=FMath::Clamp(Wanted,Velocity[Axis]-Acceleration*Step,Velocity[Axis]+Acceleration*Step);
        double Rotation=Velocity[Axis]*Step;
        if (Rotation*Difference>0.0 && FMath::Abs(Rotation)>=FMath::Abs(Difference))
        { Rotation=Difference; Velocity[Axis]=0.0; }
        Out[Axis]=FMath::UnwindDegrees(Current[Axis]+Rotation);
    }
    Out.Z=Desired.Z; LastOutput=Out; LastTime=Time;
    return true;
}

double FQuakeBotViewMotor::RestingPitch(int32 Entity,float Time,double Drop,double Distance,double FallSpeed)
{
    // People's views are not level. In 84 QuakeWorld recordings and 30 of
    // NetQuake, out of a fight, the median player looked 9 degrees down (the
    // middle half of players between 5 and 13), and the view sat exactly level
    // 3% of the time; a bot's sat level 88% of it. The floor a second's run
    // ahead, 320 units off and 46 below the eye, lies 8 degrees down. Falling
    // faster than 200 units a second, people looked down 17 degrees.
    // Climbing, they looked 7 degrees down. Each player keeps their own habit,
    // and the view drifts about it over the seconds.
    const uint32 Hash=uint32(Entity+1)*2654435761u;
    const double Habit=double((Hash>>8)&1023)/1023.0*8.0-4.0;
    const double Phase=double((Hash>>18)&1023)/1023.0*2.0*UE_DOUBLE_PI;
    const double Wander=5.0*FMath::Sin(Time*.17+Phase)+3.0*FMath::Sin(Time*.41+Phase*2.3);
    const double Floor=FMath::RadiansToDegrees(FMath::Atan2(Drop,FMath::Max(Distance,200.0)));
    const double Fall=FMath::Clamp((FallSpeed-200.0)/40.0,0.0,8.0);
    return FMath::Clamp(Floor+Habit+Wander+Fall,-30.0,40.0);
}

double FQuakeBotViewMotor::PredictBodyRoll(const FVector& BodyAngles,const FVector& Velocity,double RollSpeed,double RollAngle)
{
    const double Pitch=FMath::DegreesToRadians(BodyAngles.X),Yaw=FMath::DegreesToRadians(BodyAngles.Y),Roll=FMath::DegreesToRadians(BodyAngles.Z);
    const double SP=FMath::Sin(Pitch),SY=FMath::Sin(Yaw),CY=FMath::Cos(Yaw),SR=FMath::Sin(Roll),CR=FMath::Cos(Roll);
    const FVector Right(-SR*SP*CY+CR*SY,-SR*SP*SY-CR*CY,-SR*FMath::Cos(Pitch));
    const double Side=FVector::DotProduct(Velocity,Right);
    return FMath::Min(FMath::Abs(Side)/RollSpeed,1.0)*RollAngle*(Side<0.0 ? -1.0 : 1.0)*4.0;
}

void FQuakeBotViewMotor::Reorient(FQuakeCPlayerCommand& Command,const FVector& NewView,double BodyRollDegrees)
{
    const double Roll=FMath::DegreesToRadians(BodyRollDegrees),SR=FMath::Sin(Roll),CR=FMath::Cos(Roll);
    const auto Basis=[&](const FVector& View,FVector2D& Forward,FVector2D& Right) {
        const double Pitch=FMath::DegreesToRadians(-View.X/3.0),Yaw=FMath::DegreesToRadians(View.Y);
        const double CP=FMath::Cos(Pitch),SP=FMath::Sin(Pitch),CY=FMath::Cos(Yaw),SY=FMath::Sin(Yaw);
        Forward=FVector2D(CP*CY,CP*SY);
        Right=FVector2D(-SR*SP*CY+CR*SY,-SR*SP*SY-CR*CY);
    };
    FVector2D OldForward,OldRight,NewForward,NewRight;
    Basis(Command.ViewAngles,OldForward,OldRight); Basis(NewView,NewForward,NewRight);
    const FVector2D Wish=OldForward*Command.ForwardMove+OldRight*Command.SideMove;
    const double Determinant=NewForward.X*NewRight.Y-NewForward.Y*NewRight.X;
    if (!FMath::IsFinite(Determinant) || FMath::Abs(Determinant)<1.e-6) return;
    Command.ForwardMove=float((Wish.X*NewRight.Y-Wish.Y*NewRight.X)/Determinant);
    Command.SideMove=float((NewForward.X*Wish.Y-NewForward.Y*Wish.X)/Determinant);
    Command.ViewAngles=NewView;
}
