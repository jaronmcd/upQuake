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
struct FQuakeCPlayerCommand;

/** Native movement that settles a route-less swimmer for a rest-based replan.
 * Callers retain air, combat and special-action priorities. No state is written. */
class FQuakeBotSwimBrake
{
public:
    // Refusal leaves Command unchanged. A successful command is screened using
    // current momentum, actual hull collision, liquid contents and touch hazards.
    static bool Steer(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& ViewAngles,FQuakeCPlayerCommand& Command,bool& bControls,FString& Error);
};
