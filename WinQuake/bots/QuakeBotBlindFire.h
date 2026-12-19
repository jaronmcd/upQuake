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

/** Rockets at an opponent out of sight. In people's duels on dm2, dm4 and dm6,
 * three of five rockets are fired with no opponent in view, a third of them in
 * the two seconds after one went out of it: along the way it went, a median of
 * 11 degrees off where it was last seen and 0.7 s after, bursting on the
 * corner, the floor or the wall by where it went. A rocket bursts 8 units back
 * from where it strikes, and its blast reaches anyone within 160 units of the
 * burst that it has a clear line to, for 120 less half the distance; its firer
 * takes half of that. Into the sky it is gone without a burst. */
struct FQuakeBotBlindFire
{
    struct FPlace
    {
        FVector Origin=FVector::ZeroVector;
        double Weight=0.0;
    };
    // Where an opponent last seen standing at Seen, going at Velocity, may be
    // Ahead seconds after, as the firer, its eye at Eye looking along View
    // with a field of view FieldOfView wide, sees no one: places within its
    // run of Seen over the floor and up steps, and off ledges, that the eye
    // has no line to or that are out of its view, Seen itself among them.
    // Favor motion along the observed heading, including a short-lived
    // wall slide. Include one possible reappearance beside verified cover.
    static bool Hideouts(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Eye,const FVector& View,double FieldOfView,
        const FVector& Seen,const FVector& Velocity,double Ahead,TArray<FPlace>& Out,FString& Error);

    struct FShot
    {
        FVector Aim=FVector::ZeroVector;    // the point to fire at
        FVector Burst=FVector::ZeroVector;  // where the rocket bursts
        double Damage=0.0;                  // its blast, weighed over the places
    };
    // From a player standing at Origin and looking along Yaw, the point to
    // fire a rocket at whose burst does the most damage, weighed over Places,
    // too far from the firer to hurt it: on the floor under one of them or at
    // its body, and no more than MaxTurn degrees round from Yaw. bFound is
    // false when none does at least MinDamage.
    static bool Choose(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,double Yaw,double MaxTurn,
        TConstArrayView<FPlace> Places,double MinDamage,FShot& Out,bool& bFound,FString& Error);

    // People's out-of-sight rockets are a median of 11 degrees off where
    // they last saw the opponent, and a quarter over 32: a bot turns no more
    // than this to fire one. And they fire them on little hope, a sixth
    // bursting near enough to the opponent to hurt it at all: a bot fires
    // one whose burst it expects to do this much.
    static constexpr double MaxTurn=60.0;
    static constexpr double MinDamage=12.0;
    // A rocket leaves from 16 units above its firer's origin, along its view.
    static constexpr double LaunchHeight=16.0;
    // A burst no nearer the firer's centre than this leaves it unhurt.
    static constexpr double SafeDistance=176.0;
};
