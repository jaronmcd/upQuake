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

// Tracks coverage for the auto-training queue and writes the learned links
// beside the training trace. The roster supplies the objective measurements.
class FQuakeAutoTrainingCoverage
{
public:
    struct FStats
    {
        FString Revision;
        int32 Goals = 0;
        int32 Verified = 0;
        bool bKnown = false;
        TArray<int32> VerifiedGoals;
        FString BspHash;
    };

    struct FLink
    {
        FVector From = FVector::ZeroVector;
        FVector To = FVector::ZeroVector;
        uint32 Traversals = 0;
        bool bSwim = false;
        bool bSaved = false;
    };

    void Start(const FString& InGame, TConstArrayView<FString> Maps, const FString& InDirectory,
        const TMap<FString, FStats>& Baseline = {}, const FString& InHistoryDirectory = {},
        const TMap<FString, FString>& BspHashes = {});
    FStats PriorForMap(const FString& Map) const;
    FStats PriorForMap(const FString& Map, const FString& Revision, int32 Goals) const;
    void BeginMap(const FString& Map, int32 Round, const FStats& Before);
    void FinishMap(const FString& Map, int32 Round, const FStats& After,
        TConstArrayView<FLink> Links, const FString& Reason);
    FString ChooseNext(const FString& Current) const;
    FString GetStopReason() const;
    void Reset();

private:
    struct FMapState
    {
        FStats Baseline;
        FStats Latest;
        FString BspHash;
        int64 LastFinished = 0;
        int32 LastPass = 0;
        bool bCachedBaseline = false;
        bool bConfirmed = false;

        bool NeedsRound() const { return !bConfirmed || !Latest.bKnown || Latest.Verified < Latest.Goals; }
    };

    struct FCheckpoint
    {
        FString Map;
        int32 Round = 0;
        FStats Before;
        FStats After;
        TArray<FLink> Links;
        FString Reason;
        int32 TotalLinks = 0;
        int32 SavedLinks = 0;
    };

    FString HistoryPath(const FString& Map) const;
    TArray<FStats> ReadHistory(const FString& Map) const;
    void SaveHistory(const FString& Map, const FStats& Stats) const;
    FString DescribeQueue() const;
    void WriteReport() const;

    FString Game;
    FString Directory;
    FString HistoryDirectory;
    TArray<FString> Order;
    TMap<FString, FMapState> States;
    TOptional<FCheckpoint> Pending;
    TArray<FCheckpoint> Checkpoints;
    int64 CompletedMaps = 0;
    int32 Pass = 1;
    int32 PassesWithoutProgress = 0;
    bool bPassMadeProgress = false;
};
