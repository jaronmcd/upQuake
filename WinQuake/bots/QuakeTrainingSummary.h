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
#include "QuakeBotDebug.h"

class FJsonObject;

// Rolling totals for one training session, written beside the raw trace as
// summary.json and report.txt. The raw segments rotate away after about an
// hour of play, so an unattended cycle of many maps would otherwise keep only
// its last map. These totals are bounded and cover every map the session
// played, which is what a later review of general bot behaviour reads.
class FQuakeTrainingSummary
{
public:
    void Start(const FString& InDirectory, const FString& InSession, const TMap<FString,FString>& InSettings);
    // Writes the final files and forgets the session.
    void Stop(const FString& Reason);
    bool IsActive() const { return !Directory.IsEmpty(); }
    // The map and server clock later samples are attributed to.
    void Context(const FString& InMap, int32 InRound, double InGameTime);
    void Event(const FString& Kind, const FString& Note);
    void Sample(const TArray<FQuakeBotDebugSnapshot>& Bots);
    // Writes summary.json and report.txt now, whatever the sample cadence.
    bool Write();
    // The headline numbers, for the console.
    FString Describe() const;
    const FString& GetError() const { return Error; }
    static const TCHAR* ReportName() { return TEXT("report.txt"); }
    static const TCHAR* SummaryName() { return TEXT("summary.json"); }

private:
    // A cumulative per-bot counter observed as differences, tolerating a bot
    // whose brain restarts and counts again from zero.
    struct FCounter
    {
        int32 Total=0,Previous=-1;
        void Observe(int32 Value)
        {
            if (Previous>=0 && Value>=Previous) Total+=Value-Previous;
            Previous=Value;
        }
    };
    // A stretch with no movement and no reason for it.
    struct FStall
    {
        FString Map,Activity,Intent,Plan,Name;
        int32 Entity=0;
        double GameTime=0,Seconds=0;
        FVector Origin=FVector::ZeroVector;
    };
    struct FBot
    {
        FString Name,PlanError;
        double Seconds=0,AliveSeconds=0,StillSeconds=0,HeldSeconds=0,MovingSeconds=0,WaterSeconds=0,SpeedSeconds=0;
        double LongestStall=0;
        FCounter Transitions,StuckRoutes,FailedPlans,Confinement;
        TMap<FString,double> Activity,Intent;
        TMap<int32,double> Weapon;
        int32 Deaths=0,DeathsUnderwater=0,StallCount=0;
        float Frags=0,Water=0;
        bool bAlive=false,bSeen=false,bStalling=false;
        // The stall being measured, if any.
        FStall Stall;
    };
    struct FMapTotals
    {
        double Seconds=0;
        int32 Rounds=0;
        TMap<int32,FBot> Bots;
    };
    struct FTotals
    {
        double Seconds=0,BotSeconds=0,AliveSeconds=0,StillSeconds=0,HeldSeconds=0,SpeedSeconds=0,WaterSeconds=0,LongestStall=0;
        int32 Deaths=0,DeathsUnderwater=0,Transitions=0,StuckRoutes=0,FailedPlans=0,Confinement=0,Bots=0,StallCount=0;
        TMap<FString,double> Activity,Intent;
    };
    static FTotals Aggregate(const FMapTotals& Entry);
    FTotals Aggregate() const;
    // The maps worst first by how long their bots stood still for no reason.
    TArray<FString> RankedMaps() const;
    void EndStall(FBot& Bot);
    FString BuildReport() const;
    TSharedRef<FJsonObject> BuildSummary() const;

    FString Directory,Session,Error,Map,StartedUtc;
    TMap<FString,FString> Settings;
    TArray<FString> MapOrder;
    TMap<FString,FMapTotals> Maps;
    TArray<FStall> Stalls;
    TMap<FString,int32> PlanResults;
    TArray<FString> Notes;
    double GameTime=0,LastGameTime=-1,LastWrite=0,Sampled=0;
    int32 Round=-1,Samples=0,DroppedPlanResults=0;
};
