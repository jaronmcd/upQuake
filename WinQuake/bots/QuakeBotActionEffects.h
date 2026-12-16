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

class FQuakeCServer;

/** Bounded stock target contracts. Describes and observes; never executes QuakeC. */
class FQuakeBotActionEffects
{
public:
    enum class EStatus : uint8 { Invalid, Pending, Progress, Complete };
    struct FIdentity { int32 Entity=0; uint64 Generation=0; };
    enum class EKind : uint8 { Button, Once, Multiple, Relay, Counter, Door, Platform, Light };
    struct FContract
    {
        FIdentity Id; EKind Kind=EKind::Relay;
        FString Class,Target,Name,Model;
        uint32 Use=0,Touch=0,Owner=0,Enemy=0,Think=0,MoveDone=0,Blocked=0;
        float Solid=0,Flags=0,Wait=0,Delay=0,Count=0,State=0,Speed=0,NextThink=0,MoveType=0,LocalTime=0,Style=0;
        FVector Origin=FVector::ZeroVector,Pos1=FVector::ZeroVector,Pos2=FVector::ZeroVector;
        FVector MoveDir=FVector::ZeroVector,Velocity=FVector::ZeroVector,FinalDest=FVector::ZeroVector;
        FBox Bounds=FBox(ForceInit);
        bool bExpectedActivation=false,bExpectedRemoval=false;
    };
    struct FRecipients { FString Name; TArray<FIdentity> Entities; };
    struct FDelayedUse { FIdentity Id; FString Target; float Due=0; bool bCompleted=false; };
    struct FPlan
    {
        const FQuakeCServer* Server=nullptr;
        FIdentity Source,Client;
        int32 DesiredDevice=0;
        bool bRelevantDesiredDevice=false;
        float DelayBudget=0;
        TArray<FBox> MoverSweeps;
        TArray<FContract> Contracts;
        TArray<FRecipients> Recipients;
        // Observation records newly spawned stock delay proxies so later
        // mutation or reuse cannot disappear behind a new target string.
        mutable TArray<FDelayedUse> DelayedUses;
        mutable bool bObservedSourceDelivery=false;
    };
    struct FObservation
    {
        EStatus Status=EStatus::Invalid;
        bool bSourceConsumed=false,bPendingDelay=false;
    };
    // DesiredDevice==0 accepts the supported terminal devices as a group.
    // A held counter can make the source relevant without firing its outputs
    // yet. Supported=false is a conservative refusal, not a server error.
    static bool Capture(FQuakeCServer& Server,int32 Source,int32 DesiredDevice,int32 Client,
        FPlan& Out,bool& bSupported,FString& Error);
    // SourceCommitted means native button motion or actual trigger fire was
    // observed by its controller. Consumption alone never completes effects.
    static bool Observe(FQuakeCServer& Server,const FPlan& Plan,bool bSourceCommitted,
        FObservation& Out,FString& Error);
};
