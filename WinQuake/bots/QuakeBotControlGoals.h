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
class FQuakeCHullTrace;

/** Perceived controls ranked by their verified effects, independent of map names. */
class FQuakeBotControlGoals
{
public:
    enum class EPurpose : uint8 { Passage, Lift, HazardCover, Lighting };
    enum class EOutcome : uint8 { PlanRefused, Started, Completed, Failed, Interrupted };
    struct FGoal
    {
        int32 Source=0,Device=0;
        uint64 Generation=0;
        int32 Observer=0,Mechanism=0;
        uint64 DeviceGeneration=0,MechanismGeneration=0,StateSignature=0;
        bool bTrigger=false;
        EPurpose Purpose=EPurpose::Passage;
        double Score=0,Benefit=0,ActionSeconds=0;
        FVector Destination=FVector::ZeroVector;
    };
    bool Find(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,const FVector& Origin,
        const FVector& ViewAngles,double FieldOfView,const FVector* TravelGoal,float Time,TArray<FGoal>& Out,FString& Error);
    // Plan refusal belongs to an approach/source; execution and completion
    // belong to the downstream machinery shared by alternate controls.
    bool RecordOutcome(FQuakeCServer& Server,const FGoal& Goal,EOutcome Outcome,float Time,FString& Error);
    bool IsSuppressed(FQuakeCServer& Server,const FGoal& Goal,float Time,bool& Out,FString& Error);
    void Reset();
    static const TCHAR* Describe(EPurpose Purpose);
private:
    bool PrepareMemory(FQuakeCServer& Server,int32 Client,float Time);
    static bool Snapshot(FQuakeCServer& Server,const FGoal& Goal,FGoal& Out,bool& bValid,FString& Error);
    struct FAttempt
    {
        int32 Source=0,Mechanism=0;
        uint64 Generation=0,MechanismGeneration=0,StateSignature=0;
        float Recorded=0,RetryAt=0;
        uint8 Failures=0;
        EOutcome Outcome=EOutcome::PlanRefused;
    };
    TArray<FAttempt> Attempts;
    const FQuakeCServer* MemoryServer=nullptr;
    int32 MemoryClient=0;
    uint64 MemoryClientGeneration=0;
    float LastTime=-1.f;
};
