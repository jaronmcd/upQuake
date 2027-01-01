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

// A copied, read-only view of one owned bot. Positions and vectors use Quake
// map coordinates. WishMove is the last staged command's world-space wish
// velocity, before acceleration/collision; Enemy is a cached sighting only.
struct FQuakeBotDebugSnapshot
{
    static constexpr int32 MaxRoutePoints = 32;
    int32 Entity = 0;
    FString Name;
    FString Recovery;
    // The same state Lines describes in words, kept apart so a training
    // summary can count it without parsing the overlay's text. Activity is
    // the immediate behaviour, Intent the committed one; the counters are
    // cumulative for the bot's life, so readers take differences.
    FString Activity, Intent, PlanError;
    // What chose the destination now held, and whether the bot reached the one
    // before it. A tour leg is a change of destination, which is a different
    // event from arriving, so attributing legs needs both.
    FString GoalSource;
    int32 GoalArrivals=0, RouteDropLine=0;
    // Which part of the brain turned the view this frame, and the yaw it asked
    // for before any smoothing. A view that never rests has to be attributed
    // to whoever is asking it to move before it can be quietened.
    FString ViewSource;
    float ViewWishYaw=0.f;
    int32 RequestedReversals=0, FilteredReversals=0;
    float SteeringResponse=.5f, SteeringDamping=.5f, Panic=0.f;
    int32 Transitions=0, StuckRoutes=0, FailedPlans=0, ConfinementFrames=0, HeardPickups=0;
    int32 LearnedIntercepts=0,ContestedPlans=0,RecognizedShots=0,Forecasts=0,Shots=0,Hits=0;
    // A bot may hold still while camping, riding a platform or timing a
    // pickup. Every player stands still through a level's intermission.
    bool bCamping = false, bUsingDevice = false, bWaitingForItem = false, bIntermission = false;
    // Registered player colours: shirt in the high nibble, pants in the low.
    int32 Colors = INDEX_NONE;
    float Health=0,Armor=0,Frags=0,Water=0,Weapon=0;
    bool bAlive = false, bHasWaypoint = false, bHasGoal = false, bHasEnemy = false;
    FVector Origin = FVector::ZeroVector, Velocity = FVector::ZeroVector, WishMove = FVector::ZeroVector;
    FVector Waypoint = FVector::ZeroVector, Goal = FVector::ZeroVector, Enemy = FVector::ZeroVector;
    TArray<FVector> Route;
    TArray<FString> Lines;
};
