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

class FQuakeCHullTrace;

/** Where a bot looks with no opponent in sight: at the open ways one could
 * come from that it has not looked at lately, around the way it is going.
 * It keeps how far it can see in each of sixteen directions, measuring two
 * each think, and when its view last took each in. A look somewhere makes
 * that the last place to look again, so the view moves on across the open
 * ways in turn instead of sweeping back over the same arc. A heard sound
 * draws it to the open ways toward the sound for a while. */
class FQuakeBotGaze
{
public:
    FQuakeBotGaze();
    void Reset();
    // Measure from the eye and note what the view takes in.
    bool Observe(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Eye,double ViewYaw,float Time,FString& Error);
    // A sound from this bearing: look the open ways toward it for a while.
    void Hint(double Yaw,float Time,float Seconds);
    // The yaw to look toward, no more than Reach degrees from the way of
    // travel: TravelYaw when it is the way ahead along a route (bAhead),
    // otherwise the way the bot moves, or TravelYaw while it hardly moves.
    double Choose(double TravelYaw,double Reach,double ViewYaw,float Time,int32 Entity,bool bAhead=false);
private:
    static constexpr int32 Sectors=16;
    static constexpr double SectorWidth=360.0/Sectors;
    static double SectorYaw(int32 Sector) { return FMath::UnwindDegrees(Sector*SectorWidth); }
    double Score(int32 Sector,float Time) const;
    float Distance[Sectors]={};
    float Seen[Sectors]={};
    bool bMeasured[Sectors]={};
    int32 NextProbe=0;
    FVector LastEye=FVector::ZeroVector;
    float LastTime=-1.f;
    // How the eye has been moving, eased over a moment.
    FVector Motion=FVector::ZeroVector;
    // The chosen look: a sector, or Sectors for the way of travel.
    int32 Target=INDEX_NONE;
    double TargetYaw=0.0;
    float TargetChosen=-1.f,TargetReached=-1.f;
    double HintYaw=0.0;
    float HintUntil=-1.f;
};
