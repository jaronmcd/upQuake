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

/** A walk that would carry a bot into lava or slime. A route's last point,
 * or a ledge walked with the sideways speed a fight left, can sit so near
 * the edge that a bot running there, or coasting on once it has arrived,
 * goes over before anything else notices. Before a walking move goes out,
 * the next moments are played forward: the move held until the bot thinks
 * again, then a hard stop. If even that ends in a burning liquid, the bot
 * stops now instead, as players catch themselves at an edge; one that can
 * still stop in time walks on, so it reaches points near an edge slowly
 * rather than not at all. A drop to safe floor below is no reason to stop. */
struct FQuakeBotLedgeGuard
{
    // Wish is the world move the command asks for, its length the speed (a
    // zero one coasts); Hold is the frames until the bot next decides. When
    // the move is unsafe, OutWish is the stop to make instead and bStopping
    // is set; otherwise OutWish is Wish.
    static bool Check(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
        const FVector& Velocity,bool bGrounded,const FVector& Wish,int32 Hold,FVector& OutWish,bool& bStopping,FString& Error);
    // The move that stops a walk, or a fall's drift, without overshooting.
    static FVector Brake(const FVector& Velocity);
    // Whether the teleporter with this trigger, as things stand, sets a
    // player down in lava or slime: what the walk into it is checked for.
    static bool IsTeleportBurning(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FBox& Trigger,
        bool& bBurns,FString& Error);
};
