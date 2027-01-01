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
#include "QuakeBotRotation.h"

namespace
{
    template <typename T> void Shuffle(TArray<T>& Items, const FRandomStream& Random)
    {
        for (int32 I = Items.Num() - 1; I > 0; --I) Items.Swap(I, Random.RandRange(0, I));
    }

    int32 IndexOf(const TArray<FString>& Maps, const FString& Map)
    {
        return Maps.IndexOfByPredicate([&Map](const FString& Name) { return Name.Equals(Map, ESearchCase::IgnoreCase); });
    }
}

int32 FQuakeBotRotation::GameOf(const FString& Map)
{
    return Map.StartsWith(TEXT("q2:"), ESearchCase::IgnoreCase) ? 1 : Map.StartsWith(TEXT("q3:"), ESearchCase::IgnoreCase) ? 2 : 0;
}

const TCHAR* FQuakeBotRotation::GameName(int32 Game)
{
    return Game == 2 ? TEXT("Quake III") : Game == 1 ? TEXT("Quake II") : TEXT("Quake");
}

void FQuakeBotRotation::Start(const TArray<FString>& Maps, int32 InSeed, int32 OnlyGame)
{
    Stop();
    Random.Initialize(InSeed);
    for (const FString& Map : Maps)
    {
        const int32 Game = GameOf(Map);
        if (!Map.IsEmpty() && (OnlyGame == INDEX_NONE || Game == OnlyGame) && IndexOf(Pools[Game], Map) == INDEX_NONE) Pools[Game].Add(Map);
    }
    // the files' order is the file system's, and the seed's order shouldn't be
    for (TArray<FString>& Pool : Pools) Pool.Sort([](const FString& A, const FString& B) { return A.ToLower() < B.ToLower(); });
    Refill();
}

int32 FQuakeBotRotation::Num() const
{
    int32 Count = 0;
    for (const TArray<FString>& Pool : Pools) Count += Pool.Num();
    return Count;
}

int32 FQuakeBotRotation::Left() const
{
    int32 Count = 0;
    for (const TArray<FString>& Bag : Bags) Count += Bag.Num();
    return Count;
}

void FQuakeBotRotation::DealPass()
{
    Pass.Reset();
    for (int32 Game = 0; Game < Games; ++Game) if (!Bags[Game].IsEmpty()) Pass.Add(Game);
    Shuffle(Pass, Random);
}

void FQuakeBotRotation::Refill()
{
    if (IsEmpty()) return;
    for (int32 Game = 0; Game < Games; ++Game) { Bags[Game] = Pools[Game]; Shuffle(Bags[Game], Random); }
    DealPass();
    ++Cycle;
}

FString FQuakeBotRotation::Choose()
{
    if (IsEmpty()) return FString();
    if (Left() == 0) Refill();
    Pass.RemoveAll([this](int32 Game) { return Bags[Game].IsEmpty(); });
    if (Pass.IsEmpty()) DealPass();
    TArray<FString>& Bag = Bags[Pass[0]];
    if (!Bag.Last().Equals(Last, ESearchCase::IgnoreCase)) return Bag.Last();
    // Just played, and here again with the new cycle: another of its game's
    // goes before it, or else another game.
    if (Bag.Num() > 1) { Bag.Swap(Bag.Num() - 1, Random.RandRange(0, Bag.Num() - 2)); return Bag.Last(); }
    for (int32 Game = 0; Game < Games; ++Game)
        if (Game != Pass[0] && !Bags[Game].IsEmpty())
        {
            Pass.Remove(Game);
            Pass.Insert(Game, 0);
            break;
        }
    return Bags[Pass[0]].Last();
}

void FQuakeBotRotation::Played(const FString& Map)
{
    ++Round;
    Last = Map;
    if (IsEmpty()) return;
    if (Left() == 0) Refill();
    if (Pass.IsEmpty()) DealPass();
    const int32 Game = GameOf(Map), At = IndexOf(Bags[Game], Map);
    if (At != INDEX_NONE) Bags[Game].RemoveAt(At);
    Pass.Remove(Game);  // that was its turn
}

void FQuakeBotRotation::Reject(const FString& Map)
{
    const int32 Game = GameOf(Map);
    for (TArray<FString>* Maps : {&Pools[Game], &Bags[Game]})
    {
        const int32 At = IndexOf(*Maps, Map);
        if (At != INDEX_NONE) Maps->RemoveAt(At);
    }
}
