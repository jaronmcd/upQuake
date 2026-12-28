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
#include "QuakeBotNavigation.h"

class FQuakeCServer;

/** Validated associations between navigation links and live QuakeC triggers.
 * The server and graph must outlive this object. */
class FQuakeBotTeleports
{
public:
    bool Build(const FQuakeBotNavigation& Graph,FQuakeCServer& Server,FString& Error);
    // TriggerEntity, if given, receives the validated live trigger's edict.
    bool GetEntry(int32 Link,FVector& Center,FVector* Destination=nullptr,FBox* TriggerBounds=nullptr,int32* TriggerEntity=nullptr) const;
    FQuakeCServer* GetServer() const { return Server; }
    // A jump pad's link: thrown and flying, not set down at the far end.
    bool IsPad(int32 Link) const;
    // The last pad to throw the client since then.
    bool GetFlight(int32 Client,uint64 Sequence,FQuakeBotGeneratedNav::FPad& Out) const;
    bool WasTriggeredSince(int32 Link,int32 Client,uint64 Sequence) const;
private:
    struct FEntry
    {
        int32 Trigger=INDEX_NONE,Destination=INDEX_NONE; uint64 TriggerGeneration=0,DestinationGeneration=0; uint32 Touch=0;
        FVector Center=FVector::ZeroVector,Min=FVector::ZeroVector,Max=FVector::ZeroVector,DestinationOrigin=FVector::ZeroVector;
        FString TargetName;
        bool bPad=false; FQuakeBotGeneratedNav::FPad Pad;
    };
    struct FLivePad { int32 Entity=0; uint64 Generation=0; FQuakeBotGeneratedNav::FPad Pad; };
    TArray<FLivePad> Pads;
    FQuakeCServer* Server=nullptr;
    int32 SolidOffset=INDEX_NONE,TouchOffset=INDEX_NONE;
    int32 ClassOffset=INDEX_NONE,TargetOffset=INDEX_NONE,TargetNameOffset=INDEX_NONE,MinOffset=INDEX_NONE,MaxOffset=INDEX_NONE,OriginOffset=INDEX_NONE;
    TMap<int32,FEntry> Entries;
};
