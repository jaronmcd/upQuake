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
#include "QuakeCProgram.h"

struct FQuakeCTraceResult
{
    bool bAllSolid = false;
    bool bStartSolid = false;
    bool bInWater = false;
    bool bInOpen = false;
    float Fraction = 1.f;
    FVector EndPosition = FVector::ZeroVector;
    FVector PlaneNormal = FVector::ZeroVector;
    float PlaneDistance = 0.f;
    int32 HitEntity = 0; // World when there is no mapped entity.
};

/** upQuake: the server's edicts, read and written in place. An entity
 * is its edict number; its fields are the progs' words from entvars on. */
class FQuakeCEntityHost
{
public:
    bool IsAlive(int32 Entity) const;
    uint64 GetEntityGeneration(int32 Entity) const;
    int32 GetEntityCount() const;
    bool ReadEntityField(int32 Entity, int32 Field, int32 Count, uint32* Values, FString& Error);
    bool WriteEntityField(int32 Entity, int32 Field, int32 Count, const uint32* Values, FString& Error);
    TConstArrayView<uint32> ViewLiveEntityFields(int32 Entity) const;
};
