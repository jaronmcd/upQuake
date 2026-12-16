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

// upQuake: the map the server is running, as the bots ask about it.
// Coordinates are Quake's throughout.

enum class EQuakeSurface : uint8 { None, Metal, Stone, Ground, Wood };

struct FQuakeEntity
{
    TMap<FString, FString> Properties;
};

/** An object a weak pointer can watch: the pointer sees it go when its serial changes. */
class UObject
{
public:
    virtual ~UObject() = default;
    uint64 ObjectSerial = 0;
};

class FWeakObjectPtr
{
public:
    FWeakObjectPtr() = default;
    FWeakObjectPtr(const UObject* InObject) { *this = InObject; }
    FWeakObjectPtr& operator=(const UObject* InObject)
    { Object = const_cast<UObject*>(InObject); Serial = InObject ? InObject->ObjectSerial : 0; return *this; }
    bool IsValid() const { return Object && Serial && Object->ObjectSerial == Serial; }
    UObject* Get() const { return IsValid() ? Object : nullptr; }
private:
    UObject* Object = nullptr;
    uint64 Serial = 0;
};

struct FQuakeLevelTransform
{
    FVector TransformPosition(const FVector& Position) const { return Position; }
    FVector InverseTransformPosition(const FVector& Position) const { return Position; }
};

class AQuakeLevel : public UObject
{
public:
    // Reads the running map's entities; a new serial retires anything kept from the last.
    void Load();
    void Unload();
    TArray<FQuakeEntity> Entities;
    bool bLoaded = false;
    static FVector ParseOrigin(const FString& Text);
    static int32 NormalizePointContents(int32 Contents)
    { return Contents <= -9 && Contents >= -14 ? -3 : Contents; }
    FQuakeLevelTransform GetActorTransform() const { return {}; }
    // The light on the first lit face below a point, as R_LightPoint finds it.
    bool TryLightPoint(const FVector& WorldPosition,int32& OutLight) const;
    // How much of a sound made at Source reaches an ear at Eye, as the mixer
    // shapes what a player hears: 1 all of it, less through walls and a
    // liquid's surface. Walls is how hidden the line is, 0 open to 1 shut.
    float SoundReach(const FVector& QuakeEye,const FVector& QuakeSource,float& Walls) const;
    // What the first face a line meets is made of; Stone where it meets none.
    EQuakeSurface SurfaceOnLine(const FVector& QuakeStart, const FVector& QuakeEnd) const;
    static EQuakeSurface SurfaceOfTexture(const FString& Name);
};
