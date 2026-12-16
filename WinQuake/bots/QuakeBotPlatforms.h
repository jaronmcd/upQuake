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

class FQuakeBotNavigation;
class FQuakeCServer;

/** What a program leaves on the moving brush it spawned. id 1.06's func_plat
 * and func_door rename themselves "plat" and "door" in their spawn functions;
 * the rerelease's plats.qc and doors.qc leave the map's own classname, and
 * have no "plat" or "door" string anywhere in them. Both names mean the same
 * device, so everything that recognises one has to accept the other. */
namespace QuakeBotDevices
{
    inline bool IsPlat(const FString& ClassName)
    { return ClassName == TEXT("plat") || ClassName == TEXT("func_plat"); }
    inline bool IsDoor(const FString& ClassName)
    { return ClassName == TEXT("door") || ClassName == TEXT("func_door"); }
}

/** Conservative links between NAV platform edges and live QuakeC plats.
 * The server and graph used to build this object must outlive it. */
class FQuakeBotPlatforms
{
public:
    struct FButtonLink
    {
        int32 Platform=INDEX_NONE,Button=INDEX_NONE;
        uint64 PlatformGeneration=0,ButtonGeneration=0;
        uint32 PlatformUse=0,ButtonTouch=0;
        FString TargetName;
    };
    bool Build(const FQuakeBotNavigation& Graph,FQuakeCServer& Server,FString& Error);
    bool GetBounds(int32 Link,FBox& Bounds) const;
    bool GetPlatform(int32 Link,int32& Entity,FBox& Bounds) const;
    // Stock downward doors can be timed elevators too. Require an isolated,
    // ordinary vertical track with an automatic return, never a toggle/trap.
    static bool IsDoorLift(FQuakeCServer& Server,int32 Entity,bool& bValid,FString& Error);
    // Discover only unambiguous, live touch-button -> platform associations.
    // Call ValidateButton before acting; QuakeC may change or reuse either edict.
    static bool FindButton(FQuakeCServer& Server,int32 Platform,FButtonLink& Out,bool& bFound,FString& Error);
    static bool ValidateButton(FQuakeCServer& Server,const FButtonLink& Link,bool& bValid,FString& Error);
private:
    struct FEntry
    {
        int32 Entity=INDEX_NONE; uint64 Generation=0; FBox Base=FBox(ForceInit); float MaxRise=0;
        int32 Trigger=INDEX_NONE,ModelIndex=INDEX_NONE; uint64 TriggerGeneration=0; FBox TriggerBounds=FBox(ForceInit);
        uint32 TriggerTouch=0;
        FVector BottomOrigin=FVector::ZeroVector,TopOrigin=FVector::ZeroVector;
        bool bValidateTrack=false;
        bool bDoorLift=false;
    };
    FQuakeCServer* Server=nullptr;
    int32 ClassOffset=INDEX_NONE,SolidOffset=INDEX_NONE,MinOffset=INDEX_NONE,MaxOffset=INDEX_NONE;
    int32 EnemyOffset=INDEX_NONE,TouchOffset=INDEX_NONE,ModelOffset=INDEX_NONE;
    int32 OriginOffset=INDEX_NONE,BottomOffset=INDEX_NONE,TopOffset=INDEX_NONE;
    TMap<int32,FEntry> Entries;
};
