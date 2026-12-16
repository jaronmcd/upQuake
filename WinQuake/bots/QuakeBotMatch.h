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
#include "QuakeLimits.h"

/** Shared map selection and limits for a local botmatch. */
struct FQuakeBotMatch
{
    static constexpr int32 MostBots = FQuakeLimits::MaxBots;

    // Whether a map's entities, as text, have anywhere for a deathmatch player to start.
    static bool HasDeathmatchStart(const FString& Entities);
    // A level at random from these that HasStart says will do: the one that Choice names, or
    // any of those whose names begin with it. Not the current one, unless nothing else will do.
    // Empty if none will.
    static FString PickMap(const TArray<FString>& Maps, const FString& Choice, const FString& Current, TFunctionRef<bool(const FString&)> HasStart, FRandomStream& Random);
};
