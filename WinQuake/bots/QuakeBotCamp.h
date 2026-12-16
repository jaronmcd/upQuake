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
class FQuakeBotNavigator;

/** Selects a temporary, useful dark vantage rather than an arbitrary dark corner. */
struct FQuakeBotCamp
{
    struct FResult
    {
        bool bFound=false;
        int32 Node=INDEX_NONE;
        FVector WatchPoint=FVector::ZeroVector;
        int32 Light=255;
    };

    // Success means the search executed; Out.bFound means Navigator now owns
    // a live-screened route to the selected node. Failed candidates are bounded.
    static bool Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
        const FQuakeBotNavigation& Graph,const FQuakeBotNavigation::FWorldFit& Fit,
        FQuakeBotNavigator& Navigator,int32 Entity,const FVector& Origin,const FVector* PredictedTraffic,
        FResult& Out,FString& Error,double MinSightRange=128.0);
    // Only use positions and velocities observed while the opponent was visible
    // (or a heard position with zero velocity). This is bounded, short-lived
    // anticipation, not a query of an unseen player's current position.
    static bool Predict(const FQuakeCHullTrace& Trace,const FVector& Observed,const FVector& Velocity,
        float Age,FVector& Out,FString& Error);
    static bool StillUseful(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& Watch,bool& bUseful,FString& Error,bool bCheckSight=true);
};
