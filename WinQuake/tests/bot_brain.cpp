// Copyright (C) 2026 the upQuake developers
// Licensed under GPL version 2 or later. See LICENSE.
// The routes that come with the program, added to a player's own.
#include "QuakeBotNavMemory.h"
#include "Misc/Guid.h"
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <filesystem>

// The engine's, which Windows' linker wants even unused
extern "C" void Con_Printf(const char*, ...) {}
extern "C" void Con_DPrintf(const char*, ...) {}

using FMemoryFile = FQuakeBotNavMemory;

static FMemoryFile::FEntry Route(double X, uint32 Traversals)
{
    FMemoryFile::FEntry Entry;
    Entry.From = FVector(X, 0, 0); Entry.To = FVector(X, 64, 0);
    Entry.Bounds = FBox(FVector(X - 32, -32, -32), FVector(X + 32, 96, 96));
    Entry.Traversals = Traversals;
    return Entry;
}

int main(int Count, char** Args)
{
    assert(Count == 2);
    const FString Scratch = FString(Args[1]) / FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString Brain = Scratch / TEXT("program"), Own = Scratch / TEXT("player");
    assert(std::filesystem::create_directories(*Brain));
    assert(std::filesystem::create_directory(*Own));
    FMemoryFile::FIdentity Level;
    Level.MapName = TEXT("q2:test"); Level.Player = 3;
    Level.BspHash = Level.GraphHash = Level.MovementHash = FString(TEXT("0123456789abcdef0123456789abcdef01234567"));
    FString Error;
    TArray<FMemoryFile::FEntry> Shipped, Entries;
    for (int32 I = 0; I < 10; ++I) Shipped.Add(Route(I * 100, 5));
    assert(FMemoryFile::Save(Level, Shipped, Error, Brain));

    // Someone new knows all of them
    assert(FMemoryFile::Load(Level, Entries, Error, Own) == FMemoryFile::ELoadResult::Missing);
    assert(FMemoryFile::AddBrain(Level, Entries, Brain) == 10 && Entries.Num() == 10);

    // Someone with routes keeps theirs, and gets the others once
    Entries.Reset(); Entries.Add(Route(300, 77)); Entries.Add(Route(5000, 1));
    assert(FMemoryFile::AddBrain(Level, Entries, Brain) == 9 && Entries.Num() == 11);
    assert(Entries[0].Traversals == 77 && Entries[1].From.X == 5000);
    assert(FMemoryFile::AddBrain(Level, Entries, Brain) == 0);
    assert(FMemoryFile::Save(Level, Entries, Error, Own));      // so there are no two alike

    // A full one stays as it is
    Entries.Reset();
    for (int32 I = 0; I < FMemoryFile::MaxEntries; ++I) Entries.Add(Route(20000 + I * 8, 1));
    assert(FMemoryFile::AddBrain(Level, Entries, Brain) == 0 && Entries.Num() == FMemoryFile::MaxEntries);

    // Another version of the level, or no folder, adds none
    Entries.Reset();
    FMemoryFile::FIdentity Other = Level;
    Other.BspHash = FString(TEXT("ffffffffffffffffffffffffffffffffffffffff"));
    assert(FMemoryFile::AddBrain(Other, Entries, Brain) == 0 && FMemoryFile::AddBrain(Level, Entries, FString()) == 0);

    // Forgetting a player's leaves the program's
    assert(FMemoryFile::Clear(Level.MapName, Error, Own));
    assert(FMemoryFile::Load(Level, Entries, Error, Own) == FMemoryFile::ELoadResult::Missing);
    assert(FMemoryFile::AddBrain(Level, Entries, Brain) == 10);
    assert(FMemoryFile::Clear(Level.MapName, Error, Brain));
    assert(std::filesystem::remove(*Own));
    assert(std::filesystem::remove(*Brain));
    assert(std::filesystem::remove(*Scratch));
    std::puts("bot brain: ok");
}
