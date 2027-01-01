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

/**
 * A shuffled rotation through installed levels (sv_maprotation). Each game's
 * levels are shuffled by themselves. A pass takes one from each game that has
 * any left, in an order of its own, so a game with few levels is spread out
 * only until they run out. Every level is played before any comes back.
 * The same levels and seed give the same rotation.
 */
class FQuakeBotRotation
{
public:
    static constexpr int32 Games = 3;
    // By the prefix of its name: 0 Quake, 1 Quake II (q2:), 2 Quake III (q3:)
    static int32 GameOf(const FString& Map);
    static const TCHAR* GameName(int32 Game);

    // Maps may repeat; OnlyGame, if it isn't INDEX_NONE, leaves out the others'.
    void Start(const TArray<FString>& Maps, int32 InSeed, int32 OnlyGame = INDEX_NONE);
    void Stop() { *this = FQuakeBotRotation(); }
    bool IsEmpty() const { return Num() == 0; }

    // What to play next, the same however often it's asked until a level is
    // played or rejected. Empty with nothing left that can be played.
    FString Choose();
    // A level has started, chosen here or by someone else.
    void Played(const FString& Map);
    // It can't be played, so it isn't chosen again.
    void Reject(const FString& Map);

    int32 Num() const;
    int32 Num(int32 Game) const { return Pools[Game].Num(); }
    int32 Left() const;             // in this cycle
    int32 GetCycle() const { return Cycle; }
    int32 GetRound() const { return Round; }
    int32 GetSeed() const { return Random.GetInitialSeed(); }

private:
    void Refill();
    void DealPass();

    TArray<FString> Pools[Games], Bags[Games];  // all there are, and those yet to be played, the next one last
    TArray<int32> Pass;                         // games yet to have their turn, the next one first
    FString Last;
    FRandomStream Random;
    int32 Cycle = 0, Round = 0;
};
