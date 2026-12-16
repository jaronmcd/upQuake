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
#include "QuakeBotNavigation.h"

class FQuakeCServer;
class FQuakeCHullTrace;
struct FQuakeCPlayerCommand;

/** A way out of the water for a swimmer whose plans found no route: the
 * nearest dry floor the swim predictor reaches from where it is, swum the way
 * the predictor swims it. With nowhere to go a swimmer only brakes, and a bot
 * looking for health in a pool the routes don't leave stayed there until it
 * was shot (dm3, for a minute at a time). */
class FQuakeBotSwimOut
{
public:
    void Reset() { bHasTarget=false; TargetNode=INDEX_NONE; NextPick=-1.f; Refused.Reset(); }
    bool GetTarget(FVector& Out) const { if (bHasTarget) Out=Target; return bHasTarget; }
    // Steers toward the floor, facing it, as the predictor does: QuakeC lifts
    // a swimmer over a lip only when it faces the wall below it. Away, if
    // given, is a threat to prefer going away from. bSteering false leaves
    // Command alone: out of the water, or nothing reachable found.
    bool Steer(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FQuakeBotNavigation& Graph,
        const FQuakeBotNavigation::FWorldFit& Fit,int32 Entity,const FVector& Origin,float Water,float Time,
        const FVector* Away,FQuakeCPlayerCommand& Command,bool& bSteering,FString& Error);
private:
    bool Pick(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,const FQuakeBotNavigation& Graph,
        const FQuakeBotNavigation::FWorldFit& Fit,int32 Entity,const FVector& Origin,float Time,const FVector* Away,FString& Error);
    FVector Target=FVector::ZeroVector,ProgressOrigin=FVector::ZeroVector;
    bool bHasTarget=false;
    int32 TargetNode=INDEX_NONE;
    float NextPick=-1.f,ProgressTime=-1.f;
    // Floors the predictor couldn't reach, or the swim didn't, left alone a while.
    TMap<int32,float> Refused;
};
