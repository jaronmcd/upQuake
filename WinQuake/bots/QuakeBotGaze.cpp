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
#include "QuakeBotGaze.h"
#include "QuakeCHullTrace.h"

namespace
{
    // How far each direction is measured. Past the wall at arm's length a
    // look shows little; a direction open past this counts as fully open.
    constexpr double ProbeReach=1152.0,ArmsLength=96.0;
    // The middle of the view, where a look takes things in. The bots see
    // wider than this, but a look is aimed with the middle.
    constexpr double Attention=34.0;
    // How long a direction looked at stays looked at, falling away.
    constexpr double Forgetting=3.0;
    // How near the view must come to a look to have arrived: the view motor
    // rests within its 20-degree band.
    constexpr double Arrived=22.0;
    // Longest a look is held, arrived or not.
    constexpr float LongestLook=1.6f;
    // The way the bot is going is the way it moves, over about this long,
    // once it moves at least this fast: a route's own look and the plan
    // behind it can swing round in a moment, the bot's motion can't.
    constexpr double MotionSpan=.3,Moving=120.0;
}

FQuakeBotGaze::FQuakeBotGaze()
{
    Reset();
}

void FQuakeBotGaze::Reset()
{
    for (int32 Sector=0; Sector<Sectors; ++Sector) { Distance[Sector]=0.f; Seen[Sector]=-1000.f; bMeasured[Sector]=false; }
    NextProbe=0; LastEye=FVector::ZeroVector; LastTime=-1.f;
    Motion=FVector::ZeroVector;
    Target=INDEX_NONE; TargetYaw=0.0; TargetChosen=TargetReached=-1.f;
    HintYaw=0.0; HintUntil=-1.f;
}

bool FQuakeBotGaze::Observe(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Eye,double ViewYaw,float Time,FString& Error)
{
    Error.Reset();
    if (Eye.ContainsNaN() || Eye.GetAbsMax()>MAX_flt || !FMath::IsFinite(ViewYaw) || !FMath::IsFinite(Time))
    { Reset(); Error=TEXT("Invalid bot gaze context"); return false; }
    // Somewhere else entirely, after a teleport or a respawn, nothing measured
    // or looked at holds: measure every way at once. A sound just heard still
    // counts, unless time ran back.
    const bool bElsewhere=LastTime<0.f || Time<LastTime || FVector::DistSquared(Eye,LastEye)>FMath::Square(256.0);
    if (bElsewhere)
    {
        const double KeptYaw=HintYaw; const float KeptUntil=LastTime>=0.f && Time<LastTime ? -1.f : HintUntil;
        Reset(); HintYaw=KeptYaw; HintUntil=KeptUntil;
    }
    else if (Time>LastTime)
    {
        const double Step=Time-LastTime;
        const FVector Velocity=FVector(Eye.X-LastEye.X,Eye.Y-LastEye.Y,0)/Step;
        Motion+=(Velocity-Motion)*(1.0-FMath::Exp(-Step/MotionSpan));
    }
    for (int32 Probe=0, Count=bElsewhere ? Sectors : 2; Probe<Count; ++Probe)
    {
        const int32 Sector=NextProbe; NextProbe=(NextProbe+1)%Sectors;
        const double Yaw=FMath::DegreesToRadians(SectorYaw(Sector));
        // Doors and platforms stop a look; players don't make a way closed.
        FQuakeCTraceResult Hit;
        if (!Trace.TraceLine(Eye,Eye+FVector(FMath::Cos(Yaw),FMath::Sin(Yaw),0)*ProbeReach,1,Entity,Hit,Error)) return false;
        Distance[Sector]=Hit.bStartSolid || Hit.bAllSolid ? 0.f : static_cast<float>(FMath::Clamp(Hit.Fraction,0.f,1.f)*ProbeReach);
        bMeasured[Sector]=true;
    }
    for (int32 Sector=0; Sector<Sectors; ++Sector)
        if (FMath::Abs(FMath::FindDeltaAngleDegrees(ViewYaw,SectorYaw(Sector)))<=Attention) Seen[Sector]=Time;
    LastEye=Eye; LastTime=Time;
    return true;
}

void FQuakeBotGaze::Hint(double Yaw,float Time,float Seconds)
{
    if (!FMath::IsFinite(Yaw) || !FMath::IsFinite(Time) || !FMath::IsFinite(Seconds) || Seconds<=0.f) return;
    HintYaw=FMath::UnwindDegrees(Yaw); HintUntil=Time+Seconds;
    // A new reason to look: choose afresh rather than finish the last look.
    Target=INDEX_NONE;
}

// What a look this way would show that hasn't been seen lately: how open each
// way in the view's middle is, by how long since it was looked at. A wide
// room scores across its neighbours; a long passage in its one direction.
double FQuakeBotGaze::Score(int32 Sector,float Time) const
{
    static constexpr double Weight[3]={.5,1.0,.5};
    double Total=0.0;
    for (int32 Side=-1; Side<=1; ++Side)
    {
        const int32 Way=(Sector+Side+Sectors)%Sectors;
        if (!bMeasured[Way]) continue;
        const double Open=FMath::Clamp((Distance[Way]-ArmsLength)/(ProbeReach-ArmsLength),0.0,1.0);
        const double Unseen=1.0-FMath::Exp(-FMath::Max(0.0,double(Time-Seen[Way]))/Forgetting);
        Total+=Weight[Side+1]*Open*Unseen;
    }
    return Total;
}

double FQuakeBotGaze::Choose(double TravelYaw,double Reach,double ViewYaw,float Time,int32 Entity,bool bAhead)
{
    if (!FMath::IsFinite(TravelYaw) || !FMath::IsFinite(Reach) || !FMath::IsFinite(ViewYaw) || !FMath::IsFinite(Time))
        return FMath::IsFinite(ViewYaw) ? ViewYaw : 0.0;
    if (!bAhead && Motion.SizeSquared2D()>=Moving*Moving) TravelYaw=FMath::RadiansToDegrees(FMath::Atan2(Motion.Y,Motion.X));
    TravelYaw=FMath::UnwindDegrees(TravelYaw);
    // A sound behind may be looked toward, wherever the bot is going.
    const bool bHinted=Time<HintUntil;
    if (bHinted) Reach=180.0;
    if (Target!=INDEX_NONE)
    {
        // Hold a look until the view has rested on it a moment, as long as
        // the way of travel hasn't turned from it altogether.
        const double Yaw=Target==Sectors ? TravelYaw : TargetYaw;
        if (TargetReached<0.f && FMath::Abs(FMath::FindDeltaAngleDegrees(ViewYaw,Yaw))<=Arrived) TargetReached=Time;
        const float Dwell=.45f+.05f*static_cast<float>(FMath::Abs(Entity)%5);
        if (Time>=TargetChosen && Time-TargetChosen<LongestLook && (TargetReached<0.f || Time-TargetReached<Dwell) &&
            FMath::Abs(FMath::FindDeltaAngleDegrees(TravelYaw,Yaw))<=FMath::Min(180.0,Reach+SectorWidth)) return Yaw;
    }
    // Below this nothing is worth turning from the way ahead for.
    int32 Best=Sectors; double BestValue=.08;
    for (int32 Sector=0; Sector<Sectors; ++Sector)
    {
        const double Off=FMath::Abs(FMath::FindDeltaAngleDegrees(TravelYaw,SectorYaw(Sector)));
        if (Off>Reach) continue;
        // Where the bot is going counts for most, and the farther aside the less.
        double Value=Score(Sector,Time)*(Off<=30.0 ? 1.0 : FMath::Lerp(1.0,.45,(Off-30.0)/FMath::Max(1.0,Reach-30.0)));
        if (bHinted)
        {
            const double Toward=FMath::Abs(FMath::FindDeltaAngleDegrees(HintYaw,SectorYaw(Sector)));
            Value*=Toward<90.0 ? 1.0+3.0*FMath::Cos(FMath::DegreesToRadians(Toward)) : .25;
        }
        if (Value>BestValue) { BestValue=Value; Best=Sector; }
    }
    // The direction the bot is going in is looked along exactly.
    if (Best!=Sectors && FMath::Abs(FMath::FindDeltaAngleDegrees(TravelYaw,SectorYaw(Best)))<=SectorWidth*.5) Best=Sectors;
    Target=Best; TargetYaw=Best==Sectors ? TravelYaw : SectorYaw(Best); TargetChosen=Time; TargetReached=-1.f;
    return TargetYaw;
}
