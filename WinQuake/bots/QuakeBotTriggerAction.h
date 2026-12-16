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
#include "QuakeBotActionEffects.h"
#include "QuakeBotNavigation.h"

class FQuakeBotNavigator;
class FQuakeCServer;
class FQuakeCHullTrace;
struct FQuakeCPlayerCommand;

/** Bounded touch, retreat and observation of a verified one-shot action. */
class FQuakeBotTriggerAction
{
public:
    bool Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
        const FQuakeBotNavigation& Graph,const FQuakeBotNavigation::FWorldFit& Fit,int32 Client,
        const FVector& Origin,const FVector& Goal,float Time,bool& Found,FString& Error,int32 RequiredSource=0);
    bool Advance(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
        const FVector& Origin,float Time,FQuakeCPlayerCommand& Command,FString& Error);
    bool IsActive() const { return Trigger>0; }
    bool Succeeded() const { return bSucceeded; }
    void Reset() { Trigger=0; bObservedFired=false; Effects=FQuakeBotActionEffects::FPlan(); }
private:
    bool Valid(FQuakeCServer& Server,FString& Error,bool bAllowInactive=false) const;
    bool Safe(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FString& Error,bool bTouchOnly=false) const;
    int32 Trigger=0,Client=0;
    uint64 Generation=0;
    FBox TriggerBounds=FBox(ForceInit),WalkBounds=FBox(ForceInit),TouchBounds=FBox(ForceInit);
    FVector Start=FVector::ZeroVector,End=FVector::ZeroVector;
    FString Target;
    FQuakeBotActionEffects::FPlan Effects;
    float StartTime=0,FiredTime=0,RemoveTime=0;
    bool bApproached=false,bSucceeded=false,bObservedFired=false;
};
