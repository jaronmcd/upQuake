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
#include "QuakeBotPlatforms.h"
#include "QuakeBotActionEffects.h"

class FQuakeBotNavigator;
class FQuakeCServer;
class FQuakeCHullTrace;
struct FQuakeCPlayerCommand;

/** A bounded attempt to reach and touch a button linked to a required door. */
class FQuakeBotButtons
{
public:
    // Validate the stock owner/enemy ring, including unnamed linked leaves.
    static bool ResolveDoorOwner(FQuakeCServer& Server,int32 Door,int32& Out,bool& bValid,FString& Error);
    // A live stock touch that is harmless to native clients or only opens
    // ordinary doors. Collision, timing, direction and return checks remain.
    // A reversed track is a door that firing *closes*. One that reopens by
    // itself is still crossable where its closing sweep misses the walk, so
    // OutClosingSweeps reports the volumes such a walk must stay out of and
    // the trigger is reported safe. Without that output a reversed track
    // stays refused, which is what every caller holding no path needs.
    static bool IsSafeWalkingTrigger(FQuakeCServer& Server,int32 Trigger,bool& bSafe,FString& Error,
        TArray<FBox>* OutClosingSweeps=nullptr);
    // Every live trigger a walk may cross without the walk becoming unsafe,
    // judged by the predicate above, which checks what each one actually
    // fires. Screens and live checks capture this once and share it, because
    // the predicate validates a whole door group and is far too costly to
    // repeat for every trigger on every link. OutConditional receives the
    // triggers that are safe only away from the sweeps recorded with them;
    // without it those stay out of both results, and so stay refused.
    static bool CaptureSafeWalkingTriggers(FQuakeCServer& Server,TSet<int32>& Out,FString& Error,
        TMap<int32,TArray<FBox>>* OutConditional=nullptr);
    // The bounds of every trigger that capture doesn't put in Out, as
    // FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds excusing Out takes them,
    // with each box's entity and OutConditional, all in one scan.
    static bool CaptureWalkingTriggers(FQuakeCServer& Server,TArray<FBox>& OutUnsafe,TArray<int32>& OutUnsafeEntities,
        TMap<int32,TArray<FBox>>& OutConditional,FString& Error);
    static bool HasSequenceSource(FQuakeCServer& Server,int32 Device,int32 Client,bool& bFound,FString& Error);
    bool Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
        int32 Door,int32 Client,const FVector& Origin,float Time,bool& bFound,FString& Error);
    // Act on a perceived control for a specific verified outcome, including
    // reversed bridge movers and lights rather than only opening a gate.
    bool PlanControl(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
        int32 Source,int32 Device,int32 Client,const FVector& Origin,float Time,bool& bFound,FString& Error);
    // A caller must first identify a collision-verified lift edge and its
    // boarding point. This action never makes that edge traversable itself.
    bool PlanPlatform(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
        int32 Platform,int32 Client,const FVector& Origin,const FVector& BoardingFloor,float Time,bool& bFound,FString& Error);
    bool PlanNearbySubmerged(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,
        const FVector& Origin,float Time,bool& bFound,FString& Error);
    bool Advance(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,int32 WaterLevel,
        float Time,FQuakeCPlayerCommand& Command,FString& Error);
    bool IsActive() const { return Button>0 || (Prerequisite && Prerequisite->IsActive()); }
    bool Succeeded() const { return bSucceeded; }
    int32 GetPrerequisiteDepth() const { return Prerequisite ? 1+Prerequisite->GetPrerequisiteDepth() : 0; }
    int32 GetSourceEntity() const { return RequiredSource>0 ? RequiredSource : Prerequisite ? SuspendedEffects.Source.Entity : Button; }
    uint64 GetSourceGeneration() const { return RequiredSource>0 ? RequiredSourceGeneration : Prerequisite ? SuspendedEffects.Source.Generation : ButtonGeneration; }
    int32 GetDeviceEntity() const { return Door; }
    uint64 GetDeviceGeneration() const { return DoorGeneration; }
#if WITH_DEV_AUTOMATION_TESTS
    bool IsPlatformContactStage() const { return bPlatformAction && bApproached; }
    bool IsDoorContactStage() const { return !bPlatformAction && !SwimTrace && bApproached; }
#endif
    void Reset()
    {
        Button=Door=RequiredSource=0;
        RequiredSourceGeneration=0;
        SwimTrace=nullptr;
        SwimClient=0;
        ContactTrace=nullptr;
        ContactClient=0;
        bPlatformAction=bContactButtonMoving=bSwimSecret=bSequence=bReturnToApproach=false;
        SequenceUsed.Reset();
        SequenceEffects=FQuakeBotActionEffects::FPlan{};
        Prerequisite.Reset();
        DependencyAncestors.Reset();
        SuspendedEffects=FQuakeBotActionEffects::FPlan{};
    }
private:
    friend class FQuakeBotDoorButtonSafetyTest;
    static bool CheckGroundContact(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,int32 Button,
        const FVector& Origin,const FVector& Target,bool& bSafe,FString& Error);
    bool StartSequence(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
        int32 Device,int32 Client,const FVector& Origin,const FVector& Boarding,float Time,bool bPlatform,bool& bFound,FString& Error,
        TConstArrayView<FQuakeBotActionEffects::FIdentity> Ancestors={},int32* DependencyBudget=nullptr);
    bool SelectSequenceStep(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,float Time,bool& bFound,FString& Error,
        int32* DependencyBudget=nullptr);
    bool PlanPrerequisite(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,const FVector& Approach,
        const FQuakeBotActionEffects::FPlan& Effects,float Time,int32& Budget,bool& bFound,FString& Error);
    bool AdvancePrerequisite(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,int32 WaterLevel,
        float Time,FQuakeCPlayerCommand& Command,FString& Error);
    bool AdvanceSequence(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,int32 WaterLevel,
        float Time,FQuakeCPlayerCommand& Command,FString& Error);
    int32 Button=0,Door=0,RequiredSource=0;
    uint64 ButtonGeneration=0,DoorGeneration=0;
    uint64 RequiredSourceGeneration=0;
    float StartTime=0,DoorState=0;
    bool bApproached=false, bSucceeded=false;
    FString TargetName;
    const FQuakeCHullTrace* SwimTrace=nullptr;
    int32 SwimClient=0;
    bool bSwimSecret=false;
    FVector SecretStart=FVector::ZeroVector;
    bool bPlatformAction=false;
    bool bContactButtonMoving=false;
    FQuakeBotPlatforms::FButtonLink PlatformLink;
    FVector PlatformStart=FVector::ZeroVector;
    FBox ContactButtonBounds=FBox(ForceInit);
    const FQuakeCHullTrace* ContactTrace=nullptr;
    int32 ContactClient=0;
    bool bSequence=false,bSequenceProgress=false;
    bool bReturnToApproach=false;
    float SequenceStart=0,SequenceCommittedTime=0;
    FVector SequenceApproach=FVector::ZeroVector,SequenceBoarding=FVector::ZeroVector;
    FQuakeBotActionEffects::FPlan SequenceEffects;
    TArray<FQuakeBotActionEffects::FIdentity> SequenceUsed;
    TUniquePtr<FQuakeBotButtons> Prerequisite;
    TArray<FQuakeBotActionEffects::FIdentity> DependencyAncestors;
    FQuakeBotActionEffects::FPlan SuspendedEffects;
};
