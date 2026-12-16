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
#include "QuakeBotSenses.h"
#include "QuakeCWorldSounds.h"
#include "QuakeCHullTrace.h"
#include "QuakeLevel.h"

int32 FQuakeBotSenses::SampleLight(const FQuakeCHullTrace& Trace,const FVector& Position)
{
    const AQuakeLevel* Level=Trace.GetLevel();
    if (!Level || Position.ContainsNaN() || Position.GetAbsMax()>MAX_flt) return 255;
    const FVector World=Level->GetActorTransform().TransformPosition(Position);
    int32 Light=0;
    return Level->TryLightPoint(World,Light) ? FMath::Clamp(Light,0,255) : 255;
}

float FQuakeBotSenses::SightRange(int32 Light,float Skill)
{
    if (!FMath::IsFinite(Skill)) Skill=0.f;
    const float DarkRange=320.f+32.f*FMath::Clamp(Skill,0.f,3.f);
    return FMath::Lerp(DarkRange,2048.f,FMath::Clamp(Light,0,160)/160.f);
}

bool FQuakeBotSenses::InViewCone(const FVector& ViewAngles,const FVector& Direction,double HorizontalFovDegrees)
{
    if (ViewAngles.ContainsNaN() || Direction.ContainsNaN() || !FMath::IsFinite(HorizontalFovDegrees) ||
        HorizontalFovDegrees<=0 || HorizontalFovDegrees>360) return false;
    const FVector2D Flat(Direction.X,Direction.Y);
    if (Flat.SizeSquared()<=UE_DOUBLE_SMALL_NUMBER) return true;
    const double Yaw=FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X));
    return FMath::Abs(FMath::FindDeltaAngleDegrees(ViewAngles.Y,Yaw))<=HorizontalFovDegrees*.5;
}

float FQuakeBotSenses::SoundReach(const FQuakeCHullTrace& Trace,const FVector& Eye,const FVector& Source,float& Walls)
{
    Walls=0.f;
    const AQuakeLevel* Level=Trace.GetLevel();
    if (!Level) return 1.f;
    return Level->SoundReach(Eye,Source,Walls);
}

bool FQuakeBotSenses::CanHear(const FVector& Listener,int32 ListenerEntity,const FQuakeCHeardSound& Sound,float Time,float Reaction,
    float Reach)
{
    if (Listener.ContainsNaN() || Sound.Origin.ContainsNaN() || !FMath::IsFinite(Time) || !FMath::IsFinite(Reaction) ||
        !FMath::IsFinite(Sound.Time) || !FMath::IsFinite(Sound.Volume) || !FMath::IsFinite(Sound.Attenuation) ||
        ListenerEntity<=0 || Sound.Entity<=0 || Sound.Entity==ListenerEntity || Sound.Volume<=0.f || Sound.Attenuation<0.f ||
        Reaction<0.f || Time<Sound.Time+Reaction || Time-Sound.Time>2.f) return false;
    if (!FMath::IsFinite(Reach) || Reach<=0.f) return false;
    // What the walls take off a sound's level they take off how far it carries.
    const double Range=FMath::Min(1200.0,800.0*Sound.Volume/FMath::Max(.25,static_cast<double>(Sound.Attenuation)))*FMath::Min(Reach,1.f);
    return FVector::DistSquared(Listener,Sound.Origin)<=Range*Range;
}
