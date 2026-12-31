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
#include "QuakeLevel.h"

class AQuakeLevel;
class FQuakeBspCollision;
class FQuakeCServer;

/** upQuake: Quake BSP world hull traces and the server's entities.
 * Live traces are the server's own SV_Move; static ones sweep the map's hulls
 * as the server holds them (collide.h), so the bots' worker threads can use
 * them, and go on doing so after the server has left the map. Coordinates and returned planes are Quake's. */
class FQuakeCHullTrace
{
public:
    class FStaticSnapshot;
    FQuakeCHullTrace(FQuakeCServer& InServer, AQuakeLevel& InLevel);
    bool IsOwnedBy(const FQuakeCServer& InServer) const { return &Server==&InServer; }
    FQuakeCServer& GetServer() const { return Server; }
    AQuakeLevel* GetLevel() const;
    uint64 GetWorldRevision() const { return WorldRevision; }
    const FString& GetBspHash() const { return BspHash; }
    // Holds the running map's hulls; Reset lets go of them.
    bool Initialize(FString& Error);
    void Reset();
    bool TraceLine(const FVector& Start, const FVector& End, int32 MoveType, int32 IgnoredEntity,
        FQuakeCTraceResult& Out, FString& Error) const;
    // Shared navigation fits the larger box. Live movement probes use the
    // current player's standing box, even when the local player differs.
    struct FPlayerHull { FVector Mins=FVector(-16,-16,-24),Maxs=FVector(16,16,32); };
    FPlayerHull StandingHull() const;
    // Sweep a Quake hull through the BSP world and the server's entities.
    // MoveType follows SV_Move: 0 normal, 1 BSP only, 2 missile expansion.
    bool TraceEntityHull(const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs,
        int32 MoveType, int32 IgnoredEntity, FQuakeCTraceResult& Out, FString& Error) const;
    // Conservative broad phase for a precomputed swept player path.
    bool HasSolidEntityInBox(const FBox& Bounds,int32 IgnoredEntity,bool& bFound,FString& Error,int32 IgnoredOther=0) const;
    bool HasSolidEntityInBox(const FBox& Bounds,int32 IgnoredEntity,bool& bFound,FString& Error,TConstArrayView<int32> IgnoredOthers) const;
    bool CaptureSolidBounds(int32 IgnoredEntity,TArray<FBox>& Out,FString& Error) const;
    struct FCapturedMapBrush
    {
        int32 Entity=INDEX_NONE,ModelIndex=INDEX_NONE;
        uint64 Generation=0;
        FVector Origin=FVector::ZeroVector;
        FBox Bounds=FBox(ForceInit);
    };
    // Snapshot current SOLID_BSP map submodels. Brush models of their own
    // (the b_ boxes) have separate collision data and are not included.
    bool CaptureMapBrushes(TArray<FCapturedMapBrush>& Out,FString& Error) const;
    bool IsBspEntity(int32 Entity,bool& bIsBsp,FString& Error) const;
    bool PointContents(const FVector& Position,int32& OutContents,FString& Error) const;
    // Exact: false if any BSP leaf the segment crosses is slime, lava or sky.
    bool IsLineFreeOfHazards(const FVector& Start,const FVector& End,bool& bFree,FString& Error) const;
    // As the snapshot's.
    bool IsAnotherGames() const;
    // Whether any slime or lava BSP leaf meets the box.
    bool IsBurningNear(const FBox& Box,bool& bNear,FString& Error) const;
    // Static BSP only: callers must separately handle any dynamic ground objects.
    bool TraceWorldHull(const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs,
        FQuakeCTraceResult& Out, FString& Error) const;
    // Trace against any BSP model at the supplied Quake edict origin.
    bool TraceModelHull(int32 ModelIndex, const FVector& Origin, const FVector& Start, const FVector& End,
        const FVector& Mins, const FVector& Maxs, FQuakeCTraceResult& Out, FString& Error) const;
    TUniquePtr<FStaticSnapshot> CaptureStaticSnapshot(FString& Error) const;

    class FStaticSnapshot
    {
    public:
        bool TraceWorldHull(const FVector& Start,const FVector& End,const FVector& Mins,const FVector& Maxs,
            FQuakeCTraceResult& Out,FString& Error) const;
        bool PointContents(const FVector& Position,int32& OutContents,FString& Error) const;
        // Quake II's or III's map, built for players who climb and jump further.
        bool IsAnotherGames() const;
        bool TraceModelHull(int32 ModelIndex,const FVector& Origin,const FVector& Start,const FVector& End,
            const FVector& Mins,const FVector& Maxs,FQuakeCTraceResult& Out,FString& Error) const;
        // Combine static world collision with one frozen map brush. HitEntity
        // is 1 for the brush and 0 for the world; no live edict is retained.
        bool TraceWorldAndModelHull(int32 ModelIndex,const FVector& Origin,const FVector& Start,const FVector& End,
            const FVector& Mins,const FVector& Maxs,FQuakeCTraceResult& Out,FString& Error) const;
    private:
        friend class FQuakeCHullTrace;
        TSharedPtr<const FQuakeBspCollision, ESPMode::ThreadSafe> Geometry;
    };
private:
    bool Sweep(int32 MoveType, const FVector& Start, const FVector& End, const FVector& Mins, const FVector& Maxs,
        int32 IgnoredEntity, FQuakeCTraceResult& Out, FString& Error) const;
    FQuakeCServer& Server;
    AQuakeLevel& Level;
    TSharedPtr<const FQuakeBspCollision, ESPMode::ThreadSafe> Geometry;
    uint64 WorldRevision = 0;
    FString BspHash;
};
