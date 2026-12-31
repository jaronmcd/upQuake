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
#include "QuakeBotGeneratedNav.h"
#include "QuakeBotTeleports.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotSharedNavigation.h"
#include "QuakeBotScout.h"
#include "QuakeBotNavMemory.h"
#include "QuakeBotNavMemorySettings.h"

class FQuakeCGameWorld;
class FQuakeCServer;
class FQuakeCHullTrace;

/** The way round a map for players who move as one game's do: its graph, what
 * the bots learn of it, and the workers that make and extend it. A match has
 * one for each game its bots play, since a jump one makes another may not.
 * Used on the server's thread, between frames; the game world must outlive it. */
class FQuakeBotMapNavigation
{
public:
    FQuakeBotMapNavigation(FQuakeCGameWorld& InGame,int32 InPlayer,const FQuakeBotNavMemorySettings& InSettings);
    ~FQuakeBotMapNavigation();
    FQuakeBotMapNavigation(const FQuakeBotMapNavigation&)=delete;
    FQuakeBotMapNavigation& operator=(const FQuakeBotMapNavigation&)=delete;

    // Load the map's navigation or set about making it. Advance each frame until it's ready.
    bool Start(const FString& MapName,bool bForceGenerated,FString& Error);
    bool Advance(FString& Error);
    bool IsReady() const { return State==EState::Ready; }
    // Its bots are about to play.
    void Begin();
    // Around each frame's thinking.
    bool BeginFrame(FString& Error);
    void EndFrame(float Time);
    void Stop();
    int32 GetPlayer() const { return Player; }		// 0 Quake's, 2 or 3
    FString Describe() const;

    // Auto training's measure of it, over the bots who play its game. Cover is
    // false until the map has settled enough to be measured.
    void EnableAutoTrainingCoverage(const FQuakeAutoTrainingCoverage::FStats& Previous);
    bool Cover(int32 Joined);
    FQuakeAutoTrainingCoverage::FStats GetAutoTrainingCoverage() const;
    FQuakeAutoTrainingCoverage::FStats FinishAutoTrainingCoverage(TArray<FQuakeAutoTrainingCoverage::FLink>& OutLinks);

    FQuakeBotNavigation Graph;
    FQuakeBotNavigation::FWorldFit Fit;
    FQuakeBotTeleports Teleports;
    FQuakeBotPlatforms Platforms;
    FQuakeBotSharedNavigation SharedNavigation;

private:
    // Remembering: the saved routes are being walked again on a worker (see BeginMemory).
    enum class EState : uint8 { None,Waiting,Running,Remembering,Ready };
    bool Prepare(FString& Error);
    const TCHAR* Theirs() const;
    void CancelNavigationTasks();
    void DisableAutoTrainingCoverage();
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
    void ObserveAutoTrainingCoverage(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Joined);
    void VisitAutoTrainingGoals(const FVector& Position,const FQuakeCHullTrace& Trace,int32 IgnoredEntity);
    void ScoutAutoTrainingCoverage(float Time);
    void StartScout(TOptional<FVector> Focus={});
    void AcceptScout(FQuakeBotScout::FResult&& Result);
    bool CanScout(TOptional<FVector> Focus) const;
    FString MovementHash() const;
    FQuakeCGameWorld& Game;
    const int32 Player;
    const FQuakeBotNavMemorySettings MemorySettings;
    struct FAutoTrainingCoverage;
    TUniquePtr<FAutoTrainingCoverage> AutoTrainingCoverage;
    EState State=EState::None;
    float CaptureTime=0.f;
    TSharedPtr<FQuakeBotGeneratedNav::FCancel,ESPMode::ThreadSafe> GenerationCancel;
    UE::Tasks::TTask<FQuakeBotGeneratedNav::FResult> GenerationTask;
    TSharedPtr<FQuakeBotScout::FCancel,ESPMode::ThreadSafe> ScoutCancel;
    UE::Tasks::TTask<FQuakeBotScout::FResult> ScoutTask;
    UE::Tasks::TTask<FRemembered> MemoryTask;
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
};
