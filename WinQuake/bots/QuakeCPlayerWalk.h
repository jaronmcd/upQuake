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
#include "QuakeCHost.h"

class FQuakeCHullTrace;

/** Mutable player state for swept movement and step climbing.
 * All vectors are in Quake coordinates. Physics contacts may mutate it. */
struct FQuakeCPlayerWalkState
{
    int32 Entity = 1;
    FVector Origin = FVector::ZeroVector;
    FVector Velocity = FVector::ZeroVector;
    FVector Mins = FVector(-16, -16, -24);
    FVector Maxs = FVector(16, 16, 32);
    FVector ViewAngles = FVector::ZeroVector;
    int32 Flags = 0;
    int32 MoveType = 3; // MOVETYPE_WALK
    int32 Solid = 3; // SOLID_SLIDEBOX
    int32 GroundEntity = 0;
    int32 WaterLevel = 0;
    bool bAlive = true;
};

/** The owner must write state to its edict before each callback, execute any
 * applicable QuakeC touches and relinking, and read changes back afterwards.
 * False stops the operation; callbacks may already have had side effects. */
class IQuakeCPlayerWalkWorld
{
public:
    virtual ~IQuakeCPlayerWalkWorld() = default;
    virtual bool Sweep(const FQuakeCPlayerWalkState& State, const FVector& End, int32 MoveType,
        FQuakeCTraceResult& Out, FString& Error) = 0;
    virtual bool Impact(FQuakeCPlayerWalkState& State, int32 Other, FString& Error) = 0;
    virtual bool Relink(FQuakeCPlayerWalkState& State, FString& Error) = 0;
    virtual bool IsBsp(int32 Entity, bool& OutBsp, FString& Error) = 0;
    virtual bool IsContactCurrent(int32 Entity) const { return true; }
};

/** Adapter for the existing loaded BSP and mapped entity hulls. Collision and
 * relink callbacks are mandatory: the solver never silently skips touches. */
class FQuakeCPlayerTraceWalkWorld : public IQuakeCPlayerWalkWorld
{
public:
    using FImpact = TFunction<bool(FQuakeCPlayerWalkState&, int32, FString&)>;
    using FRelink = TFunction<bool(FQuakeCPlayerWalkState&, FString&)>;
    using FIsBsp = TFunction<bool(int32, bool&, FString&)>;
    FQuakeCPlayerTraceWalkWorld(FQuakeCHullTrace& InTrace, const FQuakeCEntityHost& InHost,
        FImpact InImpact, FRelink InRelink, FIsBsp InIsBsp)
        : Trace(InTrace), Host(InHost), ImpactCallback(MoveTemp(InImpact)), RelinkCallback(MoveTemp(InRelink)), IsBspCallback(MoveTemp(InIsBsp)) {}
    bool Sweep(const FQuakeCPlayerWalkState& State, const FVector& End, int32 MoveType,
        FQuakeCTraceResult& Out, FString& Error) override;
    bool Impact(FQuakeCPlayerWalkState& State, int32 Other, FString& Error) override;
    bool Relink(FQuakeCPlayerWalkState& State, FString& Error) override;
    bool IsBsp(int32 Entity, bool& OutBsp, FString& Error) override;
    bool IsContactCurrent(int32 Entity) const override;
private:
    FQuakeCHullTrace& Trace;
    const FQuakeCEntityHost& Host;
    FImpact ImpactCallback;
    FRelink RelinkCallback;
    FIsBsp IsBspCallback;
    int32 LastTarget = INDEX_NONE;
    uint64 LastTargetGeneration = 0;
};

enum class EQuakeCSlideBlock : uint8
{
    None = 0,
    Floor = 1 << 0,
    Wall = 1 << 1,
    DeadStop = 1 << 2
};
ENUM_CLASS_FLAGS(EQuakeCSlideBlock)

class FQuakeCPlayerWalk
{
public:
    // The caller applies gravity and performs the final frame relink.
    static bool SlideMove(FQuakeCPlayerWalkState& State, float DeltaTime, IQuakeCPlayerWalkWorld& World,
        EQuakeCSlideBlock& OutBlocked, FQuakeCTraceResult* OutWallContact, FString& Error);
    // OutWallNormal, when given, is the wall the walk slid along this frame,
    // whose friction goes by the view, or zero when there was none.
    static bool WalkMove(FQuakeCPlayerWalkState& State, float DeltaTime, bool bNoStep,
        IQuakeCPlayerWalkWorld& World, FString& Error, FVector* OutWallNormal = nullptr);
};
