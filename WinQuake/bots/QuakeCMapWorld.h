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
#include "QuakeCWorldSounds.h"

class FQuakeCServer;
class FQuakeCHullTrace;

enum class EQuakeCMapSpawnResult : uint8
{
    Worldspawn,
    Inhibited,
    MissingClassname,
    MissingFunction,
    Spawned,
    RemovedDuringSpawn
};

struct FQuakeCFullMapSpawnRecord
{
    int32 SourceIndex = INDEX_NONE;
    int32 Entity = INDEX_NONE;
    uint64 Generation = 0;
    EQuakeCMapSpawnResult Result = EQuakeCMapSpawnResult::Worldspawn;
};

/** upQuake: what the server's map holds and has seen, for the bots. */
class FQuakeCMapWorld
{
public:
    FQuakeCServer* GetOwnershipServer() const;
    FQuakeCHullTrace* GetTrace() const;
    int32 GetClientColors(int32 Entity) const;
    // A NetQuake demo of what the bot sees (sv_botglue.c), a datagram every Interval seconds.
    bool StartDemo(int32 Entity, const FString& Path, float Interval, FString& Error);
    bool StopDemo(int32 Entity, FString& Error);
    // Whole lines QuakeC broadcast with bprint since Cursor, which this advances.
    void GetBroadcastLines(uint64& Cursor, TArray<FString>& Out) const;
    const TArray<FQuakeCFullMapSpawnRecord>& GetRecords() const { return Records; }
    const TArray<TMap<FString,FString>>& GetSpawnSourceProperties() const { return SourceProperties; }
    const TArray<FQuakeCHeardSound>* GetPlayerSoundEvents() const { return &Sounds; }
    bool HasRecentPlayerMuzzleFlash(int32 Entity,const FVector& CurrentOrigin) const;
    // A player's power armor sparked taking a hit, at When: anyone looking saw it.
    bool GetPowerArmorSparks(int32 Entity,float& When,bool& bShield) const;
    // What the bots' shots did, oldest first, and by whom. Each is the business of who fired it.
    struct FHit { uint64 Sequence=0; int32 Attacker=0,Target=0,Gun=0; float Damage=0.f,Time=0.f; };
    const TArray<FHit>& GetHits() const { return Hits; }
    bool GetCvar(const FString& Name, float& Value, FString& Error) const;
    bool GetCvar(const TCHAR* Name, float& Value, FString& Error) const;

    // The engine's side.
    void Reset();
    void HeardSound(int32 Entity, const FString& Sample, float Volume, float Attenuation, const FVector& Origin);
    void MuzzleFlash(int32 Entity);
    void PowerArmor(int32 Entity,bool bShield);
    void Hit(int32 Attacker,int32 Target,int32 Gun,float Damage);
    void Broadcast(const FString& Text);

private:
    TArray<FHit> Hits;
    uint64 HitSequence=0;
    TArray<FQuakeCFullMapSpawnRecord> Records;
    TArray<TMap<FString,FString>> SourceProperties;
    TArray<FQuakeCHeardSound> Sounds;
    uint64 HearingSequence = 0;
    struct FFlash { uint64 Generation=0; float Time=0.f; FVector Origin=FVector::ZeroVector; };
    FFlash Flashes[17];
    struct FSparks { uint64 Generation=0; float Time=0.f; bool bShield=false; };
    FSparks Sparks[17];
    FString PartialLine;
    TArray<FString> Lines;
    uint64 LineSerial = 0;
};
