// Copyright (C) 2026 the upQuake developers
// Licensed under GPL version 2 or later. See LICENSE.
// The order a shuffled rotation takes the installed games' levels in.
#include "QuakeBotRotation.h"
#undef NDEBUG
#include <cassert>
#include <cstdio>

static TArray<FString> Levels(int32 Quake, int32 Quake2, int32 Quake3)
{
    TArray<FString> Maps;
    for (int32 I = 1; I <= Quake; ++I) Maps.Add(FString::Printf(TEXT("dm%d"), I));
    for (int32 I = 1; I <= Quake2; ++I) Maps.Add(FString::Printf(TEXT("q2:q2dm%d"), I));
    for (int32 I = 1; I <= Quake3; ++I) Maps.Add(FString::Printf(TEXT("q3:q3dm%d"), I));
    return Maps;
}

static FString Play(FQuakeBotRotation& Rotation)
{
    const FString Map = Rotation.Choose();
    assert(!Map.IsEmpty() && Rotation.Choose() == Map);     // asking again doesn't use one up
    Rotation.Played(Map);
    return Map;
}

// Every level once a cycle, one of each game a pass while it has any, and
// never the same twice running unless it's the only one.
static void Cycles(const TArray<FString>& Maps, int32 Seed)
{
    FQuakeBotRotation Rotation, Again;
    Rotation.Start(Maps, Seed); Again.Start(Maps, Seed);
    assert(Rotation.Num() == Maps.Num() && Rotation.GetSeed() == Seed);
    FString Previous;
    for (int32 Cycle = 1; Cycle <= 4; ++Cycle)
    {
        TSet<FString> Seen;
        TArray<int32> Order;
        for (int32 I = 0; I < Maps.Num(); ++I)
        {
            const FString Map = Play(Rotation);
            assert(Play(Again) == Map);
            assert(Maps.Num() == 1 || Map != Previous);
            assert(Maps.Contains(Map) && !Seen.Contains(Map));
            assert(Rotation.GetCycle() == Cycle && Rotation.Left() == Maps.Num() - I - 1);
            Seen.Add(Map); Order.Add(FQuakeBotRotation::GameOf(Map)); Previous = Map;
        }
        // Passes: at each, those games with levels left, each of them once. The
        // one thing that comes before it is not to repeat a level at a refill.
        int32 Left[3] = {Rotation.Num(0), Rotation.Num(1), Rotation.Num(2)}, At = 0;
        const bool bFirstMoved = Cycle > 1 && (Left[0] == 1 || Left[1] == 1 || Left[2] == 1);
        while (At < Order.Num() && !bFirstMoved)
        {
            int32 Turns = 0;
            for (const int32 Count : Left) Turns += Count > 0;
            TSet<int32> Pass;
            for (int32 I = 0; I < Turns; ++I) { const int32 Game = Order[At++]; assert(!Pass.Contains(Game)); Pass.Add(Game); --Left[Game]; }
        }
    }
    assert(Rotation.GetRound() == Maps.Num() * 4);
}

static void Explicit()
{
    for (int32 Seed = 0; Seed < 200; ++Seed)
    {
        // The level a match was started on has been played, and its game has had its turn.
        FQuakeBotRotation Rotation;
        Rotation.Start(Levels(2, 2, 2), Seed);
        Rotation.Played(TEXT("Q2:Q2DM1"));
        TSet<FString> Seen;
        for (int32 I = 0; I < 5; ++I)
        {
            const FString Map = Play(Rotation);
            assert(Map != TEXT("q2:q2dm1") && !Seen.Contains(Map) && Rotation.GetCycle() == 1);
            assert(I > 1 || FQuakeBotRotation::GameOf(Map) != 1);
            Seen.Add(Map);
        }
        // So has one somebody typed just as the next was chosen, which is still to come.
        Rotation.Start(Levels(4, 0, 0), Seed);
        const FString Chosen = Rotation.Choose(), Typed = Chosen == TEXT("dm1") ? TEXT("dm2") : TEXT("dm1");
        Rotation.Played(Typed);
        Seen.Reset();
        for (int32 I = 0; I < 3; ++I) Seen.Add(Play(Rotation));
        assert(Seen.Contains(Chosen) && !Seen.Contains(Typed));
        // At the end of a cycle too: it begins the next.
        Rotation.Played(TEXT("dm3"));
        assert(Rotation.GetCycle() == 2 && Rotation.Left() == 3);
        for (int32 I = 0; I < 3; ++I) assert(Play(Rotation) != TEXT("dm3"));
        // One that isn't in the rotation leaves it all to play.
        Rotation.Start(Levels(2, 0, 0), Seed);
        Rotation.Played(TEXT("q2:base1"));
        assert(Play(Rotation) != Play(Rotation) && Rotation.GetCycle() == 1);
    }
}

static void Failures()
{
    for (int32 Seed = 0; Seed < 200; ++Seed)
    {
        // One that won't load is passed over, and never offered again.
        FQuakeBotRotation Rotation;
        Rotation.Start(Levels(2, 1, 2), Seed);
        const FString Bad = Rotation.Choose();
        Rotation.Reject(Bad);
        assert(Rotation.Num() == 4);
        FString Previous;
        for (int32 I = 0; I < 12; ++I) { const FString Map = Play(Rotation); assert(Map != Bad && Map != Previous); Previous = Map; }
        // Even if that leaves the one that was just played at the front
        Rotation.Start(Levels(2, 1, 0), Seed);
        for (int32 I = 0; I < 3; ++I) Previous = Play(Rotation);
        Rotation.Reject(Rotation.Choose());
        assert(Rotation.Choose() != Previous);
        // All of them in turn is an end, not a search that goes on for ever.
        int32 Tries = 0;
        Rotation.Start(Levels(3, 2, 1), Seed);
        for (FString Map = Rotation.Choose(); !Map.IsEmpty(); Map = Rotation.Choose()) { Rotation.Reject(Map); ++Tries; }
        assert(Tries == 6 && Rotation.IsEmpty());
        // Nor does it matter that one was being played when its turn came to go.
        Rotation.Start(Levels(1, 1, 0), Seed);
        const FString Only = Play(Rotation); Rotation.Reject(Only);
        const FString Other = Play(Rotation);
        assert(Other != Only && Play(Rotation) == Other);
    }
}

static void Pools()
{
    FQuakeBotRotation Rotation;
    assert(Rotation.IsEmpty() && Rotation.Choose().IsEmpty());
    Rotation.Start({}, 1);
    assert(Rotation.IsEmpty() && Rotation.Choose().IsEmpty() && Rotation.GetCycle() == 0);
    // Listed twice, in whatever case, is there once; and the order of the list means nothing.
    TArray<FString> Maps = {TEXT("dm1"), TEXT("q2:q2dm1"), TEXT("DM1"), TEXT("dm2"), TEXT("q2:Q2DM1"), TEXT("")};
    Rotation.Start(Maps, 7);
    assert(Rotation.Num() == 3 && Rotation.Num(0) == 2 && Rotation.Num(1) == 1 && Rotation.Num(2) == 0);
    FQuakeBotRotation Other;
    Other.Start({TEXT("dm2"), TEXT("q2:q2dm1"), TEXT("dm1")}, 7);
    for (int32 I = 0; I < 9; ++I) assert(Play(Rotation) == Play(Other));
    // Random keeps to one game.
    Rotation.Start(Levels(3, 4, 5), 7, 1);
    assert(Rotation.Num() == 4);
    for (int32 I = 0; I < 9; ++I) assert(Play(Rotation).StartsWith(TEXT("q2:")));
    Rotation.Start(Levels(3, 0, 5), 7, 1);
    assert(Rotation.Choose().IsEmpty());
    Rotation.Stop();
    assert(Rotation.IsEmpty() && Rotation.GetRound() == 0);
    // Different seeds are different rotations.
    TSet<FString> First;
    for (int32 Seed = 0; Seed < 100; ++Seed) { Rotation.Start(Levels(5, 5, 5), Seed); First.Add(Rotation.Choose()); }
    assert(First.Num() == 15);
}

int main()
{
    for (int32 Seed = 0; Seed < 200; ++Seed)
    {
        Cycles(Levels(38, 8, 30), Seed);
        Cycles(Levels(5, 1, 2), Seed);
        Cycles(Levels(0, 3, 3), Seed);
        Cycles(Levels(6, 0, 0), Seed);
        Cycles(Levels(1, 1, 0), Seed);
        Cycles(Levels(1, 1, 1), Seed);
        Cycles(Levels(0, 1, 0), Seed);
    }
    Explicit();
    Failures();
    Pools();
    std::puts("bot rotation ok");
}
