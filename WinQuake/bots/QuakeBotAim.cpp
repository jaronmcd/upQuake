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
#include "QuakeBotAim.h"
#include "QuakeBotSkill.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

void FQuakeBotAim::LoseTarget() { TargetEntity=INDEX_NONE; Speed=FVector::ZeroVector; }

FVector FQuakeBotAim::PredictTarget(const FVector& Origin,const FVector& Target,const FVector& Velocity,double ProjectileSpeed)
{
    if (Origin.ContainsNaN() || Target.ContainsNaN() || Velocity.ContainsNaN() ||
        !FMath::IsFinite(ProjectileSpeed) || ProjectileSpeed<=0) return Target;
    const FVector Offset=Target-Origin;
    const double A=Velocity.SizeSquared()-ProjectileSpeed*ProjectileSpeed;
    const double B=2.0*FVector::DotProduct(Offset,Velocity), C=Offset.SizeSquared();
    double Time=-1.0;
    if (FMath::Abs(A)<1.e-6) { if (B<0) Time=-C/B; }
    else
    {
        const double Discriminant=B*B-4.0*A*C;
        if (Discriminant>=0 && FMath::IsFinite(Discriminant))
        {
            const double Root=FMath::Sqrt(Discriminant);
            const double First=(-B-Root)/(2.0*A), Second=(-B+Root)/(2.0*A);
            if (First>=0) Time=First;
            if (Second>=0 && (Time<0 || Second<Time)) Time=Second;
        }
    }
    return FMath::IsFinite(Time) && Time>=0 ? Target+Velocity*FMath::Min(Time,1.0) : Target;
}

FVector FQuakeBotAim::PredictFalling(const FVector& Origin,const FVector& Target,const FVector& Velocity,double Gravity,
    double ProjectileSpeed,TFunctionRef<double(const FVector& From,const FVector& To)> Clear)
{
    if (Origin.ContainsNaN() || Target.ContainsNaN() || Velocity.ContainsNaN() || !FMath::IsFinite(Gravity) || Gravity<0 ||
        !FMath::IsFinite(ProjectileSpeed) || ProjectileSpeed<=0) return Target;
    // A player's feet are 24 units below its origin. The arc over a second
    // at most is near enough a line from where the target is to where it
    // will be; three passes settle the projectile's time to get there.
    const FVector Feet(0,0,-24.0);
    FVector Point=Target;
    for (int32 Pass=0; Pass<3; ++Pass)
    {
        const double Time=FMath::Min(FVector::Dist(Origin,Point)/ProjectileSpeed,1.0);
        const FVector Arc=Target+Velocity*Time-FVector(0,0,.5*Gravity*Time*Time);
        const double Fraction=Clear(Target+Feet,Arc+Feet);
        Point=Target+(Arc-Target)*(FMath::IsFinite(Fraction) ? FMath::Clamp(Fraction,0.0,1.0) : 1.0);
    }
    return Point;
}

FVector FQuakeBotAim::RocketAimPoint(const FVector& Origin,const FVector& Eye,bool bGrounded,TFunctionRef<bool(const FVector&)> Clear)
{
    // A player's hull runs from 24 below its origin to 32 above it.
    if (bGrounded)
    {
        const FVector Low=Origin+FVector(0,0,-24.0+RocketFeetHeight);
        if (Clear(Low)) return Low;
    }
    if (Clear(Origin)) return Origin;
    return Eye;
}

bool FQuakeBotAim::Lob(const FVector& Origin,const FVector& Target,double Gravity,FLob& Out,const FThrow& Throw)
{
    if (Origin.ContainsNaN() || Target.ContainsNaN() || !FMath::IsFinite(Gravity) || Gravity<=0) return false;
    const FVector Offset=Target-Origin;
    const double Across=Offset.Size2D(),Rise=Offset.Z;
    if (Across<1.0 || !FMath::IsFinite(Across) || !FMath::IsFinite(Rise)) return false;
    const double Speed=FMath::Sqrt(Throw.Forward*Throw.Forward+Throw.Up*Throw.Up),Speed2=Speed*Speed;
    const double Discriminant=Speed2*Speed2-Gravity*(Gravity*Across*Across+2.0*Rise*Speed2);
    if (Discriminant<0) return false;
    // The throw's own elevation on the lower of the two arcs, then the view's below it.
    const double Rises=FMath::Atan((Speed2-FMath::Sqrt(Discriminant))/(Gravity*Across));
    const double Pitch=-FMath::RadiansToDegrees(Rises-(Throw.Raised>0.0 ? FMath::Asin(Throw.Raised*FMath::Cos(Rises)) :
        FMath::Atan2(Throw.Up,Throw.Forward)));
    if (Pitch<-70.0 || Pitch>80.0) return false;
    Out.Pitch=Pitch;
    Out.Yaw=FMath::RadiansToDegrees(FMath::Atan2(Offset.Y,Offset.X));
    Out.Time=Across/(Speed*FMath::Cos(Rises));
    Out.Target=Target;
    return FMath::IsFinite(Out.Time) && Out.Time>0;
}

bool FQuakeBotAim::LeadLob(const FVector& Origin,const FVector& Target,const FVector& Velocity,double Gravity,FLob& Out,const FThrow& Throw)
{
    if (Velocity.ContainsNaN() || !Lob(Origin,Target,Gravity,Out,Throw)) return false;
    // Over the ground only: a jump comes back down, and a fall ends on the floor.
    const FVector Moving(Velocity.X,Velocity.Y,0);
    for (int32 Pass=0; Pass<3; ++Pass)
        if (!Lob(Origin,Target+Moving*FMath::Min(Out.Time,1.5),Gravity,Out,Throw)) return false;
    return true;
}

FVector FQuakeBotAim::LobPosition(const FVector& Origin,double Pitch,double Yaw,double Gravity,double Time,const FThrow& Throw)
{
    // Quake's makevectors with no roll.
    const double P=FMath::DegreesToRadians(Pitch),Y=FMath::DegreesToRadians(Yaw);
    const FVector Forward(FMath::Cos(P)*FMath::Cos(Y),FMath::Cos(P)*FMath::Sin(Y),-FMath::Sin(P));
    const FVector Up(FMath::Sin(P)*FMath::Cos(Y),FMath::Sin(P)*FMath::Sin(Y),FMath::Cos(P));
    const FVector Out=Throw.Raised>0.0 ? (Forward+FVector(0,0,Throw.Raised)).GetSafeNormal()*Throw.Forward :
        Forward*Throw.Forward+Up*Throw.Up;
    return Origin+Out*Time-FVector(0,0,.5*Gravity*Time*Time);
}

double FQuakeBotAim::BeamYaw(const FVector& Direction,const FVector& RelativeVelocity,float Skill,float Weave)
{
    const double RangeSquared=Direction.SizeSquared2D();
    if (RangeSquared<=64.*64.) return 0.;
    const double Rate=FMath::RadiansToDegrees((Direction.X*RelativeVelocity.Y-Direction.Y*RelativeVelocity.X)/RangeSquared);
    return FMath::Clamp(Rate,-150.,150.)*(.4+.15*Skill)*(1.-.5*Weave);
}

bool FQuakeBotAim::Update(int32 Target,const FVector& CurrentView,const FVector& Desired,float Time,float Delta,float Skill,
    FVector& OutView,bool& bReady,FString& Error,uint32 Weapon,double Window,double TrackYaw)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotAim);
    Error.Reset(); bReady=false;
    if (Target<=0 || CurrentView.ContainsNaN() || Desired.ContainsNaN() || CurrentView.GetAbsMax()>MAX_flt ||
        Desired.GetAbsMax()>MAX_flt || !FMath::IsFinite(TrackYaw) || !FMath::IsFinite(Time) || !FMath::IsFinite(Delta) || Delta<0 || !FMath::IsFinite(Skill) || Skill<0 || Skill>3)
    { Error=TEXT("Invalid bot aim state"); return false; }
    const FQuakeBotSkill Profile=FQuakeBotSkill::FromValue(Skill);
    if (TargetEntity!=Target || Time<Acquired)
    {
        TargetEntity=Target; Acquired=Time; View=CurrentView; Speed=FVector::ZeroVector;
        // A corner shot follows a sighting with contact grace or a sound
        // that has already passed the hearing reaction delay.
        Reaction=Profile.Reaction*(Target==MAX_int32 ? .5f : Hand.FRandRange(.7f,1.15f));
        NextCorrection=Time+Reaction;
        Bias=FVector::ZeroVector;
    }
    else if (FMath::Abs(FMath::FindDeltaAngleDegrees(View.Y,CurrentView.Y))>30.0 ||
        FMath::Abs(FMath::FindDeltaAngleDegrees(View.X,CurrentView.X))>30.0)
    { View=CurrentView; Speed=FVector::ZeroVector; }
    const double Step=FMath::Min(static_cast<double>(Delta),.1);
    if (Time-Acquired>=Reaction)
    {
        // NetQuake contact turns last a median 125 ms. Hold a small
        // over/undershoot for one stroke, then correct against the live
        // bearing. Never apply a hand error to a planned blind shot.
        if (Time>=NextCorrection && Target!=MAX_int32)
        {
            NextCorrection=Time+Hand.FRandRange(.085f,.165f);
            const double Spread=1.6+(3.-Skill)*.65;
            for (int32 Axis=0; Axis<2; ++Axis)
            {
                const double Gap=FMath::FindDeltaAngleDegrees(View[Axis],Desired[Axis]);
                const double ErrorScale=FMath::Min(1.,FMath::Abs(Gap)/8.);
                Bias[Axis]=ErrorScale*Hand.FRandRange(-1.f,1.f)*(Spread+FMath::Min(3.,FMath::Abs(Gap)*.06));
            }
        }
        for (int32 Axis=0; Axis<2; ++Axis)
        {
            const double Difference=FMath::FindDeltaAngleDegrees(View[Axis],Desired[Axis]+Bias[Axis]);
            const double Gain=Target==MAX_int32 ? 6. : FMath::Abs(Difference)<20. ? 4.8 : 6.;
            // Follow a crossing target without aiming ahead of a hitscan beam.
            // Keep the same reaction, acceleration, turn cap and firing window.
            const double Follow=Axis==1 && Difference*TrackYaw>0. ? TrackYaw : 0.;
            const double DesiredSpeed=FMath::Clamp(Difference*Gain+Follow,-static_cast<double>(Profile.MaxTurnSpeed),static_cast<double>(Profile.MaxTurnSpeed));
            const double Change=Profile.TurnAcceleration*Step;
            Speed[Axis]=FMath::Clamp(DesiredSpeed,Speed[Axis]-Change,Speed[Axis]+Change);
            double Rotation=Speed[Axis]*Step;
            if (FMath::Abs(Rotation)>FMath::Abs(Difference) && Rotation*Difference>0) { Rotation=Difference; Speed[Axis]=0; }
            View[Axis]=FMath::UnwindDegrees(View[Axis]+Rotation);
        }
        // Allow a moving shot as the crosshair sweeps past. Keep pitch
        // tight for splash placement and use the real bearing, without bias.
        const double YawWindow=Window>0. ? Window : Weapon==32u ? 11. : Weapon==64u ? 9. : 6.;
        bReady=FMath::Abs(FMath::FindDeltaAngleDegrees(View.X,Desired.X))<=(Window>0. ? Window : 6.0) &&
            FMath::Abs(FMath::FindDeltaAngleDegrees(View.Y,Desired.Y))<=YawWindow;
    }
    View.Z=0; OutView=View; return true;
}
