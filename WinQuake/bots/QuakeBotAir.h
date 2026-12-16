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

class FQuakeCServer;
class FQuakeCHullTrace;
class FQuakeBotNavigation;
class FQuakeBotSharedNavigation;
struct FQuakeCPlayerCommand;

/** A short-lived emergency swim to breathable air. Targets are rechecked
 * against the live world and are not saved as navigation knowledge. */
class FQuakeBotAir
{
public:
    void Reset();
    void SetSharedNavigation(FQuakeBotSharedNavigation* Shared,const FQuakeBotNavigation* Graph)
    { SharedNavigation=Shared; NavigationGraph=Graph; }
    // On success, bFound says whether a safe local target was found and the
    // command was populated. A blocked search is not a game error.
    bool Steer(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& ViewOffset,float Time,FQuakeCPlayerCommand& Command,
        bool& bFound,FString& Error);
private:
    FVector Corner=FVector::ZeroVector,Surface=FVector::ZeroVector;
    FVector ProgressOrigin=FVector::ZeroVector;
    float NextSearch=-1.f,ProgressTime=-1.f,LastTime=-1.f;
    bool bTarget=false,bApproaching=false;
    FQuakeBotSharedNavigation* SharedNavigation=nullptr;
    const FQuakeBotNavigation* NavigationGraph=nullptr;
};
