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
#include "QuakeAutoTrainingCoverage.h"

#include "Dom/JsonObject.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "QuakeAtomicFile.h"
#include "Serialization/JsonSerializer.h"

namespace
{
    using FStats = FQuakeAutoTrainingCoverage::FStats;

    constexpr int32 MaxGoals = 65536;
    constexpr int32 KeptHistoryRevisions = 4;
    constexpr int32 MaxHistoryBytes = KeptHistoryRevisions * MaxGoals * 8 + 4096;
    constexpr int32 KeptRounds = 128;
    constexpr int32 KeptLinksPerRound = 256;
    constexpr int32 StalledPassLimit = 2;

    void SortAndDeduplicate(TArray<int32>& Values)
    {
        Values.Sort();
        int32 Count = 0;
        for (const int32 Value : Values)
        {
            if (Count == 0 || Values[Count - 1] != Value) Values[Count++] = Value;
        }
        Values.SetNum(Count, EAllowShrinking::No);
    }

    FStats Normalize(FStats Stats)
    {
        if (!Stats.bKnown || Stats.Revision.IsEmpty() || Stats.Goals < 0 || Stats.Goals > MaxGoals ||
            Stats.Verified < 0 || Stats.Verified > Stats.Goals || Stats.VerifiedGoals.Num() > MaxGoals)
        {
            return {};
        }
        if (!Stats.VerifiedGoals.IsEmpty())
        {
            Stats.VerifiedGoals.RemoveAll([&](int32 Goal) { return Goal < 0 || Goal >= Stats.Goals; });
            SortAndDeduplicate(Stats.VerifiedGoals);
            Stats.Verified = Stats.VerifiedGoals.Num();
        }
        return Stats;
    }

    bool Comparable(const FStats& A, const FStats& B)
    {
        return A.bKnown && B.bKnown && A.Goals == B.Goals && A.Revision == B.Revision &&
            (A.BspHash.IsEmpty() || B.BspHash.IsEmpty() || A.BspHash == B.BspHash);
    }

    FStats Merge(FStats Current, const FStats& Prior)
    {
        if (!Comparable(Current, Prior)) return Current;
        // Count-only snapshots can describe a round. They cannot establish
        // which objective IDs should be carried forward to the next round.
        if (Current.VerifiedGoals.Num() != Current.Verified || Prior.VerifiedGoals.Num() != Prior.Verified)
        {
            return Current.Verified >= Prior.Verified ? Current : Prior;
        }
        Current.VerifiedGoals.Append(Prior.VerifiedGoals);
        SortAndDeduplicate(Current.VerifiedGoals);
        Current.Verified = Current.VerifiedGoals.Num();
        return Current;
    }

    FString Describe(const FStats& Stats)
    {
        if (!Stats.bKnown) return TEXT("coverage unknown");
        if (Stats.Goals == 0) return TEXT("no eligible navigation goals");
        return FString::Printf(TEXT("%d/%d verified (%.1f%%), %d gaps"), Stats.Verified, Stats.Goals,
            100.0 * Stats.Verified / Stats.Goals, Stats.Goals - Stats.Verified);
    }

    TSharedRef<FJsonObject> StatsJson(const FStats& Stats, bool bIncludeGoalIds = false)
    {
        auto Value = MakeShared<FJsonObject>();
        Value->SetBoolField(TEXT("known"), Stats.bKnown);
        Value->SetStringField(TEXT("revision"), Stats.Revision);
        Value->SetStringField(TEXT("bsp_hash"), Stats.BspHash);
        Value->SetNumberField(TEXT("goals"), Stats.Goals);
        Value->SetNumberField(TEXT("verified"), Stats.Verified);
        if (bIncludeGoalIds)
        {
            TArray<TSharedPtr<FJsonValue>> Ids;
            for (const int32 Id : Stats.VerifiedGoals) Ids.Add(MakeShared<FJsonValueNumber>(Id));
            Value->SetArrayField(TEXT("verified_goals"), MoveTemp(Ids));
        }
        return Value;
    }

    FStats ReadStats(const TSharedPtr<FJsonObject>& Value)
    {
        FStats Stats;
        const TArray<TSharedPtr<FJsonValue>>* Ids = nullptr;
        if (!Value || !Value->TryGetBoolField(TEXT("known"), Stats.bKnown) || !Stats.bKnown ||
            !Value->TryGetStringField(TEXT("revision"), Stats.Revision) ||
            !Value->TryGetStringField(TEXT("bsp_hash"), Stats.BspHash) ||
            !Value->TryGetNumberField(TEXT("goals"), Stats.Goals) ||
            !Value->TryGetNumberField(TEXT("verified"), Stats.Verified) ||
            !Value->TryGetArrayField(TEXT("verified_goals"), Ids) ||
            Ids->Num() != Stats.Verified || Ids->Num() > MaxGoals)
        {
            return {};
        }
        for (const auto& Id : *Ids)
        {
            int32 Goal;
            if (!Id || !Id->TryGetNumber(Goal) || Goal < 0 || Goal >= Stats.Goals) return {};
            Stats.VerifiedGoals.Add(Goal);
        }
        SortAndDeduplicate(Stats.VerifiedGoals);
        return Stats.VerifiedGoals.Num() == Stats.Verified ? Normalize(MoveTemp(Stats)) : FStats{};
    }

    FString StableHash(const FString& Text)
    {
        const FTCHARToUTF8 Utf8(*Text);
        return FSHA1::HashBuffer(Utf8.Get(), Utf8.Length()).ToString();
    }

    TArray<TSharedPtr<FJsonValue>> VectorJson(const FVector& Value)
    {
        return {MakeShared<FJsonValueNumber>(Value.X), MakeShared<FJsonValueNumber>(Value.Y),
            MakeShared<FJsonValueNumber>(Value.Z)};
    }

    void WriteJson(const FString& Path, const TSharedRef<FJsonObject>& Root)
    {
        FString Text;
        FString Error;
        if (!FJsonSerializer::Serialize(Root, TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text)))
        {
            Error = TEXT("Cannot serialize the data");
        }
        else if (QuakeAtomicFile::WriteText(Path, Text, Error))
        {
            return;
        }
        UE_LOG(LogTemp, Warning, TEXT("Auto-train coverage could not write %s (%s)"), *Path, *Error);
    }
}

void FQuakeAutoTrainingCoverage::Start(const FString& InGame, TConstArrayView<FString> Maps,
    const FString& InDirectory, const TMap<FString, FStats>& Baseline, const FString& InHistoryDirectory,
    const TMap<FString, FString>& BspHashes)
{
    Reset();
    Game = InGame.ToLower();
    Directory = InDirectory;
    HistoryDirectory = InHistoryDirectory;
    for (const FString& Map : Maps)
    {
        if (Map.IsEmpty() || States.Contains(Map)) continue;
        Order.Add(Map);
        FMapState& State = States.Add(Map);
        State.BspHash = BspHashes.FindRef(Map);
        State.Baseline = Normalize(Baseline.FindRef(Map));
        if (State.Baseline.bKnown && State.Baseline.BspHash.IsEmpty()) State.Baseline.BspHash = State.BspHash;
        State.bConfirmed = State.Baseline.bKnown;
        for (const FStats& Previous : ReadHistory(Map))
        {
            if (!State.BspHash.IsEmpty() && State.BspHash != Previous.BspHash) continue;
            if (State.bConfirmed)
            {
                if (!Comparable(State.Baseline, Previous)) continue;
                State.Baseline = Merge(MoveTemp(State.Baseline), Previous);
            }
            else
            {
                State.Baseline = Previous;
                State.bCachedBaseline = true;
            }
            break;
        }
        State.Latest = State.Baseline;
    }
    UE_LOG(LogTemp, Display, TEXT("Auto-train coverage before first match (%s): %s"), *Game, *DescribeQueue());
    for (const FString& Map : Order)
    {
        const FMapState& State = States.FindChecked(Map);
        UE_LOG(LogTemp, Display, TEXT("  %s  %s%s"), *Map, *Describe(State.Baseline),
            State.bCachedBaseline ? TEXT(" (previous run)") : TEXT(""));
    }
    WriteReport();
}

FQuakeAutoTrainingCoverage::FStats FQuakeAutoTrainingCoverage::PriorForMap(const FString& Map) const
{
    const FMapState* State = States.Find(Map);
    return State ? State->Latest : FStats{};
}

FQuakeAutoTrainingCoverage::FStats FQuakeAutoTrainingCoverage::PriorForMap(const FString& Map,
    const FString& Revision, int32 Goals) const
{
    const FMapState* State = States.Find(Map);
    if (!State) return {};
    const auto Matches = [&](const FStats& Stats)
    {
        return Stats.bKnown && Stats.Revision == Revision && Stats.Goals == Goals &&
            (State->BspHash.IsEmpty() || State->BspHash == Stats.BspHash);
    };
    if (Matches(State->Latest)) return State->Latest;
    for (const FStats& Snapshot : ReadHistory(Map))
    {
        if (Matches(Snapshot)) return Snapshot;
    }
    return {};
}

void FQuakeAutoTrainingCoverage::BeginMap(const FString& Map, int32 Round, const FStats& Before)
{
    FMapState* State = States.Find(Map);
    if (!State || Pending.IsSet()) return;

    FStats Snapshot = Normalize(Before);
    if (Snapshot.bKnown)
    {
        if (Snapshot.BspHash.IsEmpty()) Snapshot.BspHash = State->BspHash;
        State->BspHash = Snapshot.BspHash;
        const FStats Prior = PriorForMap(Map, Snapshot.Revision, Snapshot.Goals);
        Snapshot = Merge(MoveTemp(Snapshot), Prior);
    }
    State->bConfirmed = true;
    State->Latest = Snapshot;
    FCheckpoint& Checkpoint = Pending.Emplace();
    Checkpoint.Map = Map;
    Checkpoint.Round = Round;
    Checkpoint.Before = MoveTemp(Snapshot);
    UE_LOG(LogTemp, Display, TEXT("Auto-train coverage before %s round %d: %s"),
        *Map, Round, *Describe(Checkpoint.Before));
}

void FQuakeAutoTrainingCoverage::FinishMap(const FString& Map, int32 Round, const FStats& After,
    TConstArrayView<FLink> Links, const FString& Reason)
{
    if (!Pending.IsSet() || Pending->Map != Map || Pending->Round != Round) return;

    FCheckpoint Checkpoint = MoveTemp(Pending.GetValue());
    Pending.Reset();
    FMapState& State = States.FindChecked(Map);
    Checkpoint.After = Normalize(After);
    if (Checkpoint.After.bKnown && Checkpoint.After.BspHash.IsEmpty()) Checkpoint.After.BspHash = State.BspHash;
    Checkpoint.After = Merge(MoveTemp(Checkpoint.After), Checkpoint.Before);
    Checkpoint.Reason = Reason.Left(160);
    Checkpoint.TotalLinks = Links.Num();
    for (const FLink& Link : Links)
    {
        if (Link.bSaved) ++Checkpoint.SavedLinks;
        if (Checkpoint.Links.Num() < KeptLinksPerRound && !Link.From.ContainsNaN() && !Link.To.ContainsNaN())
        {
            Checkpoint.Links.Add(Link);
        }
    }

    const bool bComparable = Comparable(Checkpoint.Before, Checkpoint.After);
    const int32 NewGoals = bComparable ? Checkpoint.After.Verified - Checkpoint.Before.Verified : 0;
    const FString Delta = bComparable ? FString::Printf(TEXT("+%d verified"), NewGoals) : TEXT("no baseline comparison");
    UE_LOG(LogTemp, Display, TEXT("Auto-train coverage after %s round %d: %s (%s), %d new links, %d saved"),
        *Map, Round, *Describe(Checkpoint.After), *Delta, Checkpoint.TotalLinks, Checkpoint.SavedLinks);

    State.Latest = Checkpoint.After.bKnown ? Checkpoint.After : Checkpoint.Before;
    State.LastFinished = ++CompletedMaps;
    State.LastPass = Pass;
    bPassMadeProgress |= NewGoals > 0;
    bool bPassFinished = true;
    for (const auto& Entry : States)
    {
        if (Entry.Value.NeedsRound() && Entry.Value.LastPass != Pass)
        {
            bPassFinished = false;
            break;
        }
    }
    if (bPassFinished)
    {
        PassesWithoutProgress = bPassMadeProgress ? 0 : PassesWithoutProgress + 1;
        bPassMadeProgress = false;
        ++Pass;
    }

    SaveHistory(Map, Checkpoint.After);
    Checkpoint.Before.VerifiedGoals.Empty();
    Checkpoint.After.VerifiedGoals.Empty();
    if (Checkpoints.Num() == KeptRounds) Checkpoints.RemoveAt(0, EAllowShrinking::No);
    Checkpoints.Add(MoveTemp(Checkpoint));
    UE_LOG(LogTemp, Display, TEXT("Auto-train coverage across maps: %s"), *DescribeQueue());
    WriteReport();
}

FString FQuakeAutoTrainingCoverage::ChooseNext(const FString& Current) const
{
    if (PassesWithoutProgress >= StalledPassLimit) return {};

    FString Next;
    FString Fallback;
    double BestFraction = -1;
    int32 BestGap = -1;
    int64 BestAge = MAX_int64;
    for (const FString& Map : Order)
    {
        const FMapState& State = States.FindChecked(Map);
        if (!State.NeedsRound() || State.LastPass == Pass) continue;
        if (Map == Current)
        {
            Fallback = Map;
            continue;
        }
        const FStats& Stats = State.Latest;
        const int32 Gap = Stats.Goals - Stats.Verified;
        const double Fraction = !Stats.bKnown ? 1.0 : Stats.Goals > 0 ? double(Gap) / Stats.Goals : 0.0;
        if (Fraction > BestFraction || (Fraction == BestFraction &&
            (Gap > BestGap || (Gap == BestGap && State.LastFinished < BestAge))))
        {
            Next = Map;
            BestFraction = Fraction;
            BestGap = Gap;
            BestAge = State.LastFinished;
        }
    }
    return Next.IsEmpty() ? Fallback : Next;
}

FString FQuakeAutoTrainingCoverage::GetStopReason() const
{
    if (Order.IsEmpty()) return TEXT("no eligible maps");
    for (const auto& Entry : States)
    {
        if (!Entry.Value.NeedsRound()) continue;
        return PassesWithoutProgress >= StalledPassLimit ? TEXT("two coverage passes found no new verified goals") : FString();
    }
    return TEXT("all eligible navigation goals verified");
}

void FQuakeAutoTrainingCoverage::Reset()
{
    *this = FQuakeAutoTrainingCoverage();
}

FString FQuakeAutoTrainingCoverage::HistoryPath(const FString& Map) const
{
    if (HistoryDirectory.IsEmpty()) return {};
    const FString Key = StableHash(Game + TEXT("\n") + Map.ToLower());
    return FPaths::ConvertRelativePathToFull(HistoryDirectory / TEXT("coverage-history") / (Key + TEXT(".json")));
}

TArray<FQuakeAutoTrainingCoverage::FStats> FQuakeAutoTrainingCoverage::ReadHistory(const FString& Map) const
{
    const FString Path = HistoryPath(Map);
    if (Path.IsEmpty()) return {};
    const int64 Size = IFileManager::Get().FileSize(*Path);
    if (Size <= 0 || Size > MaxHistoryBytes) return {};

    FString Text;
    TSharedPtr<FJsonObject> Root;
    const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
    int32 Schema = 0;
    FString SavedGame;
    FString SavedMap;
    if (!FFileHelper::LoadFileToString(Text, *Path) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root ||
        !Root->TryGetNumberField(TEXT("schema"), Schema) || Schema != 1 ||
        !Root->TryGetStringField(TEXT("game"), SavedGame) || SavedGame != Game ||
        !Root->TryGetStringField(TEXT("map"), SavedMap) || SavedMap != Map ||
        !Root->TryGetArrayField(TEXT("revisions"), Entries) || Entries->Num() > KeptHistoryRevisions)
    {
        return {};
    }

    TArray<FStats> History;
    for (const auto& Entry : *Entries)
    {
        const TSharedPtr<FJsonObject>* Object = nullptr;
        if (!Entry || !Entry->TryGetObject(Object)) continue;
        FStats Stats = ReadStats(*Object);
        if (Stats.bKnown) History.Add(MoveTemp(Stats));
    }
    return History;
}

void FQuakeAutoTrainingCoverage::SaveHistory(const FString& Map, const FStats& Stats) const
{
    if (!Stats.bKnown || Stats.VerifiedGoals.Num() != Stats.Verified) return;
    const FString Path = HistoryPath(Map);
    if (Path.IsEmpty()) return;
    FSystemWideCriticalSection Lock(TEXT("QuakeBotCoverage-") + StableHash(Path.ToLower()), FTimespan::FromMilliseconds(250));
    if (!Lock.IsValid())
    {
        UE_LOG(LogTemp, Warning, TEXT("Auto-train coverage could not lock the history for %s"), *Map);
        return;
    }

    FStats Combined = Stats;
    TArray<TSharedPtr<FJsonValue>> Entries;
    for (const FStats& Previous : ReadHistory(Map))
    {
        if (Comparable(Combined, Previous)) Combined = Merge(MoveTemp(Combined), Previous);
        else if (Entries.Num() < KeptHistoryRevisions - 1) Entries.Add(MakeShared<FJsonValueObject>(StatsJson(Previous, true)));
    }
    Entries.Insert(MakeShared<FJsonValueObject>(StatsJson(Combined, true)), 0);
    auto Root = MakeShared<FJsonObject>();
    Root->SetNumberField(TEXT("schema"), 1);
    Root->SetStringField(TEXT("game"), Game);
    Root->SetStringField(TEXT("map"), Map);
    Root->SetArrayField(TEXT("revisions"), MoveTemp(Entries));
    WriteJson(Path, Root);
}

FString FQuakeAutoTrainingCoverage::DescribeQueue() const
{
    int32 KnownMaps = 0;
    int32 CachedMaps = 0;
    int64 Goals = 0;
    int64 Verified = 0;
    for (const auto& Entry : States)
    {
        const FMapState& State = Entry.Value;
        if (!State.Latest.bKnown) continue;
        ++KnownMaps;
        if (State.bCachedBaseline && !State.bConfirmed) ++CachedMaps;
        Goals += State.Latest.Goals;
        Verified += State.Latest.Verified;
    }
    return FString::Printf(TEXT("%lld/%lld verified goals across %d measured maps (%d from history), %d maps unknown"),
        Verified, Goals, KnownMaps, CachedMaps, Order.Num() - KnownMaps);
}

void FQuakeAutoTrainingCoverage::WriteReport() const
{
    if (Directory.IsEmpty()) return;

    auto Root = MakeShared<FJsonObject>();
    Root->SetNumberField(TEXT("schema"), 1);
    Root->SetStringField(TEXT("game"), Game);
    Root->SetNumberField(TEXT("omitted_maps"), CompletedMaps - Checkpoints.Num());
    TArray<TSharedPtr<FJsonValue>> Baseline;
    for (const FString& Map : Order)
    {
        const FMapState& State = States.FindChecked(Map);
        auto Entry = StatsJson(State.Baseline);
        Entry->SetStringField(TEXT("map"), Map);
        Entry->SetBoolField(TEXT("cached"), State.bCachedBaseline);
        Baseline.Add(MakeShared<FJsonValueObject>(Entry));
    }
    Root->SetArrayField(TEXT("baseline"), MoveTemp(Baseline));

    TArray<TSharedPtr<FJsonValue>> Maps;
    for (const FCheckpoint& Checkpoint : Checkpoints)
    {
        auto Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("map"), Checkpoint.Map);
        Entry->SetNumberField(TEXT("round"), Checkpoint.Round);
        Entry->SetObjectField(TEXT("before"), StatsJson(Checkpoint.Before));
        Entry->SetObjectField(TEXT("after"), StatsJson(Checkpoint.After));
        Entry->SetBoolField(TEXT("comparable"), Comparable(Checkpoint.Before, Checkpoint.After));
        Entry->SetStringField(TEXT("reason"), Checkpoint.Reason);
        Entry->SetNumberField(TEXT("omitted_links"), Checkpoint.TotalLinks - Checkpoint.Links.Num());
        Entry->SetNumberField(TEXT("saved_links"), Checkpoint.SavedLinks);
        TArray<TSharedPtr<FJsonValue>> Links;
        for (const FLink& Link : Checkpoint.Links)
        {
            auto Value = MakeShared<FJsonObject>();
            Value->SetArrayField(TEXT("from"), VectorJson(Link.From));
            Value->SetArrayField(TEXT("to"), VectorJson(Link.To));
            Value->SetStringField(TEXT("kind"), Link.bSwim ? TEXT("swim") : TEXT("walk"));
            Value->SetNumberField(TEXT("traversals"), Link.Traversals);
            Value->SetBoolField(TEXT("saved"), Link.bSaved);
            Links.Add(MakeShared<FJsonValueObject>(Value));
        }
        Entry->SetArrayField(TEXT("links"), MoveTemp(Links));
        Maps.Add(MakeShared<FJsonValueObject>(Entry));
    }
    Root->SetArrayField(TEXT("maps"), MoveTemp(Maps));
    WriteJson(Directory / TEXT("coverage.json"), Root);
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQuakeAutoTrainingCoverageTest, "Quake.Bot.AutoTraining.CoverageQueue",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FQuakeAutoTrainingCoverageTest::RunTest(const FString& Parameters)
{
    const FString Root = FPaths::ProjectSavedDir() / TEXT("Automation/AutoTrainingCoverage") /
        FGuid::NewGuid().ToString(EGuidFormats::Digits);
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Root, false, true); };
    const FString Session = Root / TEXT("session");
    const FString History = Root / TEXT("history");
    const FString HighName = TEXT("high");
    const FString LowName = TEXT("low");
    const FString DoneName = TEXT("done");
    const TArray<FString> Maps{LowName, HighName, DoneName};
    const FStats High{TEXT("rev"), 8, 2, true, {0, 1}, TEXT("bsp-high")};
    const FStats Low{TEXT("rev"), 4, 2, true, {1, 3}, TEXT("bsp-low")};
    const FStats Done{TEXT("rev"), 1, 1, true, {0}, TEXT("bsp-done")};
    const TMap<FString, FStats> Baseline{{HighName, High}, {LowName, Low}, {DoneName, Done}};
    const TMap<FString, FString> Hashes{{HighName, High.BspHash}, {LowName, Low.BspHash}, {DoneName, Done.BspHash}};

    FQuakeAutoTrainingCoverage Coverage;
    Coverage.Start(TEXT("id1"), Maps, Session, Baseline, History, Hashes);
    TestEqual(TEXT("largest gap fraction starts the queue"), Coverage.ChooseNext({}), HighName);
    Coverage.BeginMap(HighName, 1, High);
    const FStats HighNew{High.Revision, High.Goals, 1, true, {2}, High.BspHash};
    const FQuakeAutoTrainingCoverage::FLink Link{FVector(0, 1, 2), FVector(30, 1, 2), 3, false, true};
    Coverage.FinishMap(HighName, 1, HighNew, MakeArrayView(&Link, 1), TEXT("frag limit"));
    Coverage.FinishMap(HighName, 1, HighNew, MakeArrayView(&Link, 1), TEXT("duplicate"));
    TestEqual(TEXT("objectives union against the same round baseline"), Coverage.PriorForMap(HighName).Verified, 3);
    TestEqual(TEXT("each incomplete map gets one round before a repeat"), Coverage.ChooseNext(HighName), LowName);

    auto PlayUnchanged = [&](const FString& Map, int32 Round, const FStats& Stats)
    {
        Coverage.BeginMap(Map, Round, Stats);
        Coverage.FinishMap(Map, Round, Stats, {}, TEXT("frag limit"));
    };
    PlayUnchanged(LowName, 2, Low);
    TestEqual(TEXT("a pass with progress keeps the session running"), Coverage.ChooseNext(LowName), HighName);
    PlayUnchanged(HighName, 3, High);
    PlayUnchanged(LowName, 4, Low);
    TestEqual(TEXT("one stalled pass leaves room for another attempt"), Coverage.ChooseNext(LowName), HighName);
    PlayUnchanged(HighName, 5, High);
    PlayUnchanged(LowName, 6, Low);
    TestTrue(TEXT("two stalled passes halt the queue"), Coverage.ChooseNext(LowName).IsEmpty());
    TestTrue(TEXT("stop describes the stalled gaps"), Coverage.GetStopReason().Contains(TEXT("no new verified goals")));

    FString Report;
    TSharedPtr<FJsonObject> Json;
    if (!TestTrue(TEXT("writes the coverage artifact"), FFileHelper::LoadFileToString(Report, *(Session / TEXT("coverage.json")))) ||
        !TestTrue(TEXT("coverage is complete JSON"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Report), Json)))
    {
        return false;
    }
    const auto& Checkpoints = Json->GetArrayField(TEXT("maps"));
    if (!TestEqual(TEXT("one checkpoint per completed match"), Checkpoints.Num(), 6)) return false;
    const TSharedPtr<FJsonObject> First = Checkpoints[0]->AsObject();
    TestTrue(TEXT("the learned link and save status are present"), First->GetArrayField(TEXT("links"))[0]->AsObject()->GetBoolField(TEXT("saved")));
    TestEqual(TEXT("before and after preserve the objective denominator"),
        First->GetObjectField(TEXT("before"))->GetNumberField(TEXT("goals")),
        First->GetObjectField(TEXT("after"))->GetNumberField(TEXT("goals")));

    const TArray<FString> HighOnly{HighName};
    FQuakeAutoTrainingCoverage Restart;
    Restart.Start(TEXT("id1"), HighOnly, {}, {}, History, Hashes);
    TestEqual(TEXT("reads objective IDs across sessions"), Restart.PriorForMap(HighName, High.Revision, High.Goals).Verified, 3);
    TestFalse(TEXT("a changed objective revision does not reuse old observations"), Restart.PriorForMap(HighName, TEXT("new-rev"), High.Goals).bKnown);
    Restart.Start(TEXT("id1"), HighOnly, {}, {}, History, {{HighName, TEXT("new-bsp")}});
    TestFalse(TEXT("a changed BSP invalidates the startup history"), Restart.PriorForMap(HighName).bKnown);
    Restart.Start(TEXT("hipnotic"), HighOnly, {}, {}, History, Hashes);
    TestFalse(TEXT("a different game cannot reuse observations for its namesake map"), Restart.PriorForMap(HighName).bKnown);
    return true;
}
#endif
