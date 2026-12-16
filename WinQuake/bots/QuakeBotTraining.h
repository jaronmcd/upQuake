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

/** Session policy only: observing scores never changes a bot or its learning. */
struct FQuakeBotTraining
{
    static TArray<FString> MakePlaylist(TArray<FString> Maps, TFunctionRef<bool(const FString&)> CanPlay);
    static FString NextMap(const TArray<FString>& Maps, const FString& Current, bool bCycle);
    void Start(TArray<FString> InMaps, int32 InLimit);
    void Stop() { bActive=false; Maps.Reset(); ResetRound(); }
    void ResetRound() { Winner=0; AdvanceAt=0; bRequested=false; }
    bool Observe(FQuakeCServer& Server, int32 Bots, double Now, FString& Error);
    bool Ready(double Now) const { return bActive && Winner>0 && !bRequested && Now>=AdvanceAt; }
    void Requested() { bRequested=true; }
    bool IsActive() const { return bActive; }
    int32 GetWinner() const { return Winner; }
    int32 GetLimit() const { return Limit; }
    const TArray<FString>& GetMaps() const { return Maps; }
private:
    TArray<FString> Maps;
    int32 Limit=20, Winner=0;
    double AdvanceAt=0;
    bool bActive=false, bRequested=false;
};
