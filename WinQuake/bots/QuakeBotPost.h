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

/** Where to wait for an item that's nearly back: off it, watching a way in,
 * as Quake II's players hold a room. */
struct FQuakeBotPost
{
    struct FResult
    {
        bool bFound=false;
        FVector Stand=FVector::ZeroVector,Watch=FVector::ZeroVector;	// a player's origin, and an eye's height over a way in
        int32 Entrances=0;	// how many it sees
    };
    static constexpr double Reach=384.0;	// from the item
    // Longer than this isn't holding a room but camping in it. Quake II's
    // armor is back in 20 seconds.
    static constexpr float Longest=20.5f;
    // Item is where a player taking it stands. Hint is the way from it that
    // someone is expected from, or zero. Sight says whether one point is seen
    // from another, and Walk whether it's a straight and safe walk there and
    // back; both are false on an error.
    static bool Plan(const TArray<FQuakeBotNavigation::FNode>& Nodes,const TArray<FQuakeBotNavigation::FLink>& Links,const TArray<uint8>& Clear,
        const FVector& Item,const FVector& Hint,double Within,TFunctionRef<bool(const FVector&,const FVector&,bool&)> Sight,
        TFunctionRef<bool(const FVector&,const FVector&,bool&)> Walk,FResult& Out);
};
