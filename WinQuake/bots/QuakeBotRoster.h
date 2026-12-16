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
#include "QuakeAutoTrainingCoverage.h"
#include "QuakeBotNavigation.h"
#include "QuakeBotTeleports.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotSharedNavigation.h"
#include "QuakeBotScout.h"
#include "QuakeBotNavMemory.h"
#include "QuakeBotNavMemorySettings.h"

class FQuakeBotBrain;
class FQuakeCGameWorld;
struct FQuakeBotDebugSnapshot;
enum class EQuakeBotPersonality : uint8;
struct FQuakeBotStyle;

/** Experimental native-client roster. The owned game world must outlive it.
 * Start, Think and Stop are called only between game-world frames. */
class FQuakeBotRoster
{
public:
    explicit FQuakeBotRoster(FQuakeCGameWorld& InGame);
    ~FQuakeBotRoster();
    FQuakeBotRoster(const FQuakeBotRoster&)=delete;
    FQuakeBotRoster& operator=(const FQuakeBotRoster&)=delete;
    bool Start(const FString& MapName,int32 Count,FString& Error,TConstArrayView<float> Skills={},bool bForceGenerated=false);
    /** The shirt and pants a bot wears, as Quake's colour byte: two palette rows, the shirt's in
     * the high four bits and the pants' in the low four. Rows 14 and 15 start at palette index
     * 224, where the fullbright colours begin, and those are drawn unlit, so a bot wearing one
     * would glow in the dark. Quake's own color command holds a player at row 13 for that
     * reason, and this keeps to the same rows. */
    static int32 ColorsFor(int32 Index);
    static bool ParseCount(const FString& Text,int32& Out,FString& Error);
    static bool ParseSkills(const FString& Text,int32 Count,TArray<float>& Out,FString& Error);
    bool Think(FString& Error);
    bool Stop(FString& Error);
    void EnableAutoTrainingCoverage(const FQuakeAutoTrainingCoverage::FStats& Previous={});
    FQuakeAutoTrainingCoverage::FStats GetAutoTrainingCoverage() const;
    FQuakeAutoTrainingCoverage::FStats FinishAutoTrainingCoverage(TArray<FQuakeAutoTrainingCoverage::FLink>& OutLinks);
    void DisableAutoTrainingCoverage();
    // Change only the highest occupied slot, between game-world frames. This
    // keeps the roster contiguous for presentation and level transitions.
    bool Add(FString& Error);
    bool RemoveLast(FString& Error);
    int32 Num() const { return Clients.Num(); }
    TArray<float> GetSkills() const;
    bool IsGenerating() const { return GenerationState!=EGenerationState::None; }
    // No result for an absent or no-longer-owned bot slot.
    bool GetDebugLines(int32 Entity,TArray<FString>& Out) const;
    bool GetDebugSnapshot(int32 Entity,FQuakeBotDebugSnapshot& Out,bool bDetails = true) const;
    /** How many of the roster's bots hold a live client. The rest are waiting for a
     * deathmatch spawn point with nobody in it. */
    int32 NumJoined() const { return JoinedClients; }
    /** The character a bot slot plays, fixed when the slot is first filled; INDEX_NONE for a slot without one. */
    int32 GetCharacter(int32 Index) const { return SlotCharacters.IsValidIndex(Index) ? SlotCharacters[Index] : INDEX_NONE; }
    /** A bot's record since it joined, on the measure its style evolves by:
     * kills (frags gained), deaths and seconds played. It outlasts Stop, and
     * the next Start clears it. */
    bool GetRecord(int32 Index,int32& Kills,int32& Deaths,float& Seconds) const;
#if WITH_DEV_AUTOMATION_TESTS
    bool IsGenerationRunning() const { return GenerationState==EGenerationState::Running; }
    FString DescribeLastDecision(int32 Entity) const;
    float GetSkillOverride(int32 Entity) const;
    bool GetStyle(int32 Entity,FQuakeBotStyle& Out) const;
    bool GetCampStats(int32 Entity,int32& Attempts,int32& Routes,int32& Visits,bool& bHolding) const;
    double GetCampPlanMaxMs(int32 Entity) const;
#endif
private:
    friend class FQuakeCGameWorld;

    // Remembering: the saved routes are being walked again on a worker, and
    // the bots join when it is done (see BeginMemory).
    enum class EGenerationState : uint8 { None,Waiting,Running,Remembering };
    void CancelNavigationTasks();
    bool StartClients(int32 Count,TConstArrayView<float> Skills,FString& Error);
    bool FinishClients(int32 Count,TConstArrayView<float> Skills,FString& Error);
    // QuakeC gives an arriving player the first deathmatch point with nobody in
    // it, and falls back to the point it used last when they are all occupied,
    // telefragging whoever stands there. No id map has more than ten points, so
    // a whole roster joining in one frame kills its own tail. These capture the
    // points once, test them for a player the program would count, and let bots
    // arrive as points come free.
    bool CaptureSpawnSpots(FString& Error);
    bool IsJoinSafe(bool& bSafe,FString& Error) const;
    bool JoinNextClient(FString& Error);
    bool JoinWaitingClients(FString& Error);
    // With -QuakeBotDemos, each bot's view is recorded from its join until it leaves.
    void StartDemo(int32 Entity,const FString& Name);
    void StopDemo(int32 Entity);
    // The character each slot plays, asked of the lineup once. The roster keeps
    // its own list because a new match resets the lineup before the outgoing
    // roster's last update, which would otherwise credit the incoming
    // characters with the old match's play.
    TArray<int32> SlotCharacters;
    bool ResolveCharacter(int32 Index,FString& Error);
    TArray<int32> RecordKills,RecordDeaths;
    TArray<float> RecordTime;
    // Each character's career: time, frags and deaths from its edict, kills by
    // weapon and opponent from the obituaries. See FQuakeBotCharacters.
    void JoinCareer(int32 Index);
    void UpdateCareers();
    // Every few minutes, each bot's result moves its character's style; see
    // FQuakeBotCharacters::FEvolution.
    void EndPeriod(float Now);
    TArray<int32> PeriodFrags,PeriodDeaths;
    TArray<float> PeriodTime;
    float PeriodStart=-1.f;
    TArray<float> CareerFrags;
    TArray<bool> CareerAlive;
    float CareerTime=-1.f,NextProfileSave=0.f;
    uint64 BroadcastCursor=0;
    // Each saved route is walked again, both ways where its return is needed,
    // before it is taken back: on a well-trained map a thousand or more walks,
    // tens of milliseconds. They test the map's fixed geometry only, so they
    // run on a worker from a snapshot of it, and TakeMemory adds the routes
    // that still walk in the frame it finishes, exactly as if walked there.
    struct FRemembered
    {
        struct FCheck
        {
            bool bWalks=false,bReturns=false;
            FBox Bounds=FBox(ForceInit),ReturnBounds=FBox(ForceInit);
            EQuakeBotNavTraversal ReturnKind=EQuakeBotNavTraversal::Walk;
        };
        TArray<FQuakeBotNavMemory::FEntry> Entries;
        TArray<FCheck> Checks;
    };
    bool BeginMemory();
    void TakeMemory(FRemembered&& Remembered);
    // Generated navigation's map and whether it was limited, told once the bots start.
    TOptional<TPair<FString,bool>> GeneratedNotice;
    void AnnounceGenerated();
    void SaveMemory();
    void CaptureAutoTrainingCoverage(FQuakeCServer& Server,const FQuakeCHullTrace& Trace);
    void ObserveAutoTrainingCoverage(FQuakeCServer& Server,const FQuakeCHullTrace& Trace);
    void VisitAutoTrainingGoals(const FVector& Position,const FQuakeCHullTrace& Trace,int32 IgnoredEntity);
    void ScoutAutoTrainingCoverage(float Time);
    void StartScout(TOptional<FVector> Focus={});
    void AcceptScout(FQuakeBotScout::FResult&& Result);
    bool CanScout(TOptional<FVector> Focus) const;
    FString MovementHash() const;
    FQuakeCGameWorld& Game;
    FQuakeBotNavigation Graph;
    FQuakeBotNavigation::FWorldFit Fit;
    FQuakeBotTeleports Teleports;
    FQuakeBotPlatforms Platforms;
    FQuakeBotSharedNavigation SharedNavigation;
    struct FAutoTrainingCoverage;
    TUniquePtr<FAutoTrainingCoverage> AutoTrainingCoverage;
    TArray<TUniquePtr<FQuakeBotBrain>> Clients;
    // The deathmatch points of the current map, the number of leading Clients
    // entries that hold a live QuakeC client, and when the wait for a free
    // point began. Joins are always in roster order.
    TArray<FVector> SpawnSpots;
    int32 JoinedClients=0;
    float JoinWaitSince=-1.f;
    EGenerationState GenerationState=EGenerationState::None;
    FString GenerationMap;
    int32 GenerationCount=0;
    float GenerationCaptureTime=0.f;
    TArray<float> GenerationSkills;
    TSharedPtr<FQuakeBotGeneratedNav::FCancel,ESPMode::ThreadSafe> GenerationCancel;
    UE::Tasks::TTask<FQuakeBotGeneratedNav::FResult> GenerationTask;
    TSharedPtr<FQuakeBotScout::FCancel,ESPMode::ThreadSafe> ScoutCancel;
    UE::Tasks::TTask<FQuakeBotScout::FResult> ScoutTask;
    UE::Tasks::TTask<FRemembered> MemoryTask;
    FQuakeBotNavMemorySettings MemorySettings;
    FQuakeBotNavMemory::FIdentity MemoryIdentity;
    FString MemoryDirectory,MemoryStatus;
    uint64 MemoryClearEpoch=0,SavedRevision=0;
    int64 ScoutCursor=0;
    int32 BaseNodeCount=0,ScoutBaseNodes=0,LoadedWalks=0;
    // Importing saved knowledge does not spend this map session's discovery
    // budget. All shared indices remain append-only, including loaded routes.
    int32 RuntimeScoutWalks=0,GlobalScoutWalks=0,RuntimeScoutNodes=0;
    float NextScoutTime=0.f,NextSaveTime=0.f;
    bool bSurveyExhausted=false,bFocusedScout=false,bMemoryReady=false;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FQuakeBotNavLearningTest;
    friend class FQuakeBotWaterLearningTest;
    friend class FQuakeBotScoutCapacityTest;
    friend class FQuakeBotRosterReachabilityTest;
    TOptional<FQuakeBotNavMemorySettings> TestMemorySettings;
#endif
    int32 PlanningTurn=0;
    bool bOwnsTransitions=false;
};
