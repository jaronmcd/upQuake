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
#include "QuakeTrainingSummary.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
    // A bot slower than this is standing still. Death, camping, a wait for
    // a device or pickup, and intermission account for legitimate pauses.
    // Pauses shorter than the floor are collision jitter, not a fault.
    constexpr double StillSpeed=16.0,StallFloor=2.0,MaxSampleSeconds=2.0,WriteSeconds=30.0;
    constexpr int32 KeptStalls=48,ReportedStalls=12,KeptPlanResults=64,KeptNotes=512,KeptMaps=256;

    FString Duration(double Seconds)
    {
        const int32 Whole=FMath::Max(0,FMath::RoundToInt(Seconds));
        if (Whole>=3600) return FString::Printf(TEXT("%dh %02dm"),Whole/3600,(Whole/60)%60);
        if (Whole>=60) return FString::Printf(TEXT("%dm %02ds"),Whole/60,Whole%60);
        return FString::Printf(TEXT("%ds"),Whole);
    }
    FString Percent(double Part,double Whole)
    {
        return Whole>0 ? FString::Printf(TEXT("%.1f%%"),100.0*Part/Whole) : FString(TEXT("n/a"));
    }
    FString PerMinute(int32 Count,double Seconds)
    {
        return Seconds>0 ? FString::Printf(TEXT("%.2f"),Count*60.0/Seconds) : FString(TEXT("n/a"));
    }
    // Quake weapon bits, with the three Scourge of Armagon adds. Another
    // mission pack weapon prints as its bit, which is still comparable.
    FString WeaponName(int32 Weapon)
    {
        switch (Weapon)
        {
        case 128: return TEXT("mjolnir");
        case 65536: return TEXT("proximity gun");
        case 8388608: return TEXT("laser cannon");
        case 1: return TEXT("shotgun");
        case 2: return TEXT("super shotgun");
        case 4: return TEXT("nailgun");
        case 8: return TEXT("super nailgun");
        case 16: return TEXT("grenade launcher");
        case 32: return TEXT("rocket launcher");
        case 64: return TEXT("lightning gun");
        case 4096: return TEXT("axe");
        default:
        {
            int32 Bit=0;
            for (uint32 Rest=static_cast<uint32>(FMath::Max(Weapon,1)); Rest>1; Rest>>=1) ++Bit;
            return FString::Printf(TEXT("weapon bit %d"),Bit);
        }
        }
    }
    template<typename ValueType>
    TArray<TPair<FString,ValueType>> Ranked(const TMap<FString,ValueType>& Values,int32 Limit=0)
    {
        TArray<TPair<FString,ValueType>> Result;
        for (const auto& Pair : Values) Result.Add(Pair);
        Result.Sort([](const TPair<FString,ValueType>& A,const TPair<FString,ValueType>& B) { return A.Value>B.Value; });
        if (Limit>0 && Result.Num()>Limit) Result.SetNum(Limit);
        return Result;
    }
    // "travel 38%, fight 21%" for the shares worth naming.
    FString Shares(const TMap<FString,double>& Values,double Whole,int32 Limit)
    {
        FString Text;
        for (const auto& Pair : Ranked(Values,Limit))
        {
            if (Whole>0 && Pair.Value/Whole<0.005) continue;
            if (!Text.IsEmpty()) Text+=TEXT(", ");
            Text+=FString::Printf(TEXT("%s %s"),*Pair.Key,*Percent(Pair.Value,Whole));
        }
        return Text.IsEmpty() ? TEXT("none recorded") : Text;
    }
    TArray<TSharedPtr<FJsonValue>> VectorField(const FVector& Value)
    {
        TArray<TSharedPtr<FJsonValue>> Result;
        for (double Component : {Value.X,Value.Y,Value.Z})
            Result.Add(MakeShared<FJsonValueNumber>(FMath::IsFinite(Component) ? FMath::RoundToDouble(Component) : 0));
        return Result;
    }
    double Rounded(double Value) { return FMath::IsFinite(Value) ? FMath::RoundToDouble(Value*10)/10 : 0; }
    void SetShares(const TSharedRef<FJsonObject>& Object,const TCHAR* Field,const TMap<FString,double>& Values)
    {
        auto Shares=MakeShared<FJsonObject>();
        for (const auto& Pair : Values) Shares->SetNumberField(Pair.Key,Rounded(Pair.Value));
        Object->SetObjectField(Field,Shares);
    }
}

void FQuakeTrainingSummary::Start(const FString& InDirectory,const FString& InSession,const TMap<FString,FString>& InSettings)
{
    Directory=InDirectory; Session=InSession; Settings=InSettings; Error.Reset();
    StartedUtc=FDateTime::UtcNow().ToIso8601();
    Map.Reset(); MapOrder.Reset(); Maps.Reset(); Stalls.Reset(); PlanResults.Reset(); Notes.Reset();
    GameTime=0; LastGameTime=-1; Sampled=0; Round=-1; Samples=0; DroppedPlanResults=0;
    LastWrite=FPlatformTime::Seconds();
    Write();
}

void FQuakeTrainingSummary::Stop(const FString& Reason)
{
    if (!IsActive()) return;
    for (auto& Entry : Maps) for (auto& Bot : Entry.Value.Bots) EndStall(Bot.Value);
    Event(TEXT("stop"),Reason);
    Write();
    Directory.Reset(); Session.Reset();
}

void FQuakeTrainingSummary::Context(const FString& InMap,int32 InRound,double InGameTime)
{
    if (!IsActive()) return;
    GameTime=FMath::IsFinite(InGameTime) ? InGameTime : 0;
    const FString Name=InMap.IsEmpty() ? FString(TEXT("unknown")) : InMap;
    if (Map==Name && Round==InRound) return;
    // A new map starts a new clock, and no stall carries across the load.
    if (FMapTotals* Previous=Maps.Find(Map))
    {
        for (auto& Bot : Previous->Bots) EndStall(Bot.Value);
        Write();
    }
    Map=Name; Round=InRound; LastGameTime=-1;
    if (!MapOrder.Contains(Map) && MapOrder.Num()<KeptMaps) MapOrder.Add(Map);
    ++Maps.FindOrAdd(Map).Rounds;
}

void FQuakeTrainingSummary::Event(const FString& Kind,const FString& Note)
{
    // Map entries are already a column of the report, so only the events a
    // reader acts on are kept: the marks, the results and the session edges.
    if (!IsActive() || Kind==TEXT("round") || Notes.Num()>=KeptNotes) return;
    Notes.Add(FString::Printf(TEXT("%s\t%s\t%.1f\t%s"),*Kind,*Map,GameTime,
        *Note.Left(512).Replace(TEXT("\n"),TEXT(" ")).Replace(TEXT("\t"),TEXT(" "))));
}

void FQuakeTrainingSummary::EndStall(FBot& Bot)
{
    if (!Bot.bStalling) return;
    Bot.bStalling=false;
    if (Bot.Stall.Seconds<StallFloor) return;
    ++Bot.StallCount;
    Bot.LongestStall=FMath::Max(Bot.LongestStall,Bot.Stall.Seconds);
    Stalls.Add(Bot.Stall);
    if (Stalls.Num()>KeptStalls)
    {
        Stalls.Sort([](const FStall& A,const FStall& B) { return A.Seconds>B.Seconds; });
        Stalls.SetNum(KeptStalls);
    }
}

void FQuakeTrainingSummary::Sample(const TArray<FQuakeBotDebugSnapshot>& Bots)
{
    if (!IsActive()) return;
    if (Map.IsEmpty()) { Map=TEXT("unknown"); if (!MapOrder.Contains(Map)) MapOrder.Add(Map); }
    // Game time is the clock the bots live in, so a pause or a map load adds
    // nothing. A gap wider than one sample is not play, and is not counted.
    double Seconds=LastGameTime>=0 ? GameTime-LastGameTime : 0;
    if (!(Seconds>0) || Seconds>MaxSampleSeconds) Seconds=0;
    LastGameTime=GameTime;
    ++Samples; Sampled+=Seconds;
    FMapTotals& Totals=Maps.FindOrAdd(Map);
    Totals.Seconds+=Seconds;
    for (const FQuakeBotDebugSnapshot& Snapshot : Bots)
    {
        FBot& Bot=Totals.Bots.FindOrAdd(Snapshot.Entity);
        if (!Snapshot.Name.IsEmpty()) Bot.Name=Snapshot.Name;
        Bot.Transitions.Observe(Snapshot.Transitions); Bot.StuckRoutes.Observe(Snapshot.StuckRoutes);
        Bot.FailedPlans.Observe(Snapshot.FailedPlans); Bot.Confinement.Observe(Snapshot.ConfinementFrames);
        // The plan field reports what planning last concluded, success or
        // failure. Count each conclusion once, when it is first reported.
        if (!Snapshot.PlanError.IsEmpty() && Snapshot.PlanError!=Bot.PlanError)
        {
            if (int32* Count=PlanResults.Find(Snapshot.PlanError)) ++*Count;
            else if (PlanResults.Num()<KeptPlanResults) PlanResults.Add(Snapshot.PlanError,1);
            else ++DroppedPlanResults;
        }
        Bot.PlanError=Snapshot.PlanError;
        // A death is the change, not the waiting that follows it.
        if (Bot.bSeen && Bot.bAlive && !Snapshot.bAlive)
        {
            ++Bot.Deaths;
            if (Bot.Water>=3.f) ++Bot.DeathsUnderwater;
        }
        Bot.Seconds+=Seconds; Bot.Frags=Snapshot.Frags; Bot.Water=Snapshot.Water;
        Bot.bAlive=Snapshot.bAlive; Bot.bSeen=true;
        const FString Activity=Snapshot.Activity.IsEmpty() ? FString(TEXT("unrecorded")) : Snapshot.Activity;
        Bot.Activity.FindOrAdd(Activity)+=Seconds;
        Bot.Intent.FindOrAdd(Snapshot.Intent.IsEmpty() ? FString(TEXT("unrecorded")) : Snapshot.Intent)+=Seconds;
        if (!Snapshot.bAlive) { EndStall(Bot); continue; }
        Bot.AliveSeconds+=Seconds;
        if (Snapshot.Water>=2.f) Bot.WaterSeconds+=Seconds;
        if (Snapshot.Weapon>0.f) Bot.Weapon.FindOrAdd(static_cast<int32>(Snapshot.Weapon))+=Seconds;
        const double Speed=Snapshot.Velocity.ContainsNaN() ? 0 : Snapshot.Velocity.Size();
        Bot.SpeedSeconds+=Speed*Seconds;
        if (Speed>=StillSpeed) { Bot.MovingSeconds+=Seconds; EndStall(Bot); continue; }
        if (Snapshot.bCamping || Snapshot.bUsingDevice || Snapshot.bWaitingForItem || Snapshot.bIntermission)
        { Bot.HeldSeconds+=Seconds; EndStall(Bot); continue; }
        Bot.StillSeconds+=Seconds;
        if (!Bot.bStalling)
        {
            Bot.bStalling=true;
            Bot.Stall=FStall(); Bot.Stall.Map=Map; Bot.Stall.Entity=Snapshot.Entity; Bot.Stall.Name=Bot.Name;
            Bot.Stall.GameTime=GameTime; Bot.Stall.Origin=Snapshot.Origin;
        }
        Bot.Stall.Seconds+=Seconds; Bot.Stall.Activity=Activity; Bot.Stall.Intent=Snapshot.Intent;
        Bot.Stall.Plan=Snapshot.PlanError;
    }
    if (FPlatformTime::Seconds()-LastWrite>=WriteSeconds) Write();
}

FQuakeTrainingSummary::FTotals FQuakeTrainingSummary::Aggregate(const FMapTotals& Entry)
{
    FTotals Result; Result.Seconds=Entry.Seconds; Result.Bots=Entry.Bots.Num();
    for (const auto& Pair : Entry.Bots) Result.BotSeconds+=Pair.Value.Seconds;
    for (const auto& Pair : Entry.Bots)
    {
        const FBot& Bot=Pair.Value;
        Result.AliveSeconds+=Bot.AliveSeconds; Result.StillSeconds+=Bot.StillSeconds;
        Result.HeldSeconds+=Bot.HeldSeconds; Result.SpeedSeconds+=Bot.SpeedSeconds; Result.WaterSeconds+=Bot.WaterSeconds;
        Result.Deaths+=Bot.Deaths; Result.DeathsUnderwater+=Bot.DeathsUnderwater;
        Result.Transitions+=Bot.Transitions.Total; Result.StuckRoutes+=Bot.StuckRoutes.Total;
        Result.FailedPlans+=Bot.FailedPlans.Total; Result.Confinement+=Bot.Confinement.Total;
        Result.StallCount+=Bot.StallCount; Result.LongestStall=FMath::Max(Result.LongestStall,Bot.LongestStall);
        for (const auto& Share : Bot.Activity) Result.Activity.FindOrAdd(Share.Key)+=Share.Value;
        for (const auto& Share : Bot.Intent) Result.Intent.FindOrAdd(Share.Key)+=Share.Value;
    }
    return Result;
}

FQuakeTrainingSummary::FTotals FQuakeTrainingSummary::Aggregate() const
{
    FTotals Result; TSet<int32> Seen;
    for (const auto& Entry : Maps)
    {
        const FTotals Part=Aggregate(Entry.Value);
        Result.Seconds+=Part.Seconds; Result.BotSeconds+=Part.BotSeconds;
        Result.AliveSeconds+=Part.AliveSeconds; Result.StillSeconds+=Part.StillSeconds;
        Result.HeldSeconds+=Part.HeldSeconds; Result.SpeedSeconds+=Part.SpeedSeconds; Result.WaterSeconds+=Part.WaterSeconds;
        Result.Deaths+=Part.Deaths; Result.DeathsUnderwater+=Part.DeathsUnderwater; Result.Transitions+=Part.Transitions;
        Result.StuckRoutes+=Part.StuckRoutes; Result.FailedPlans+=Part.FailedPlans; Result.Confinement+=Part.Confinement;
        Result.StallCount+=Part.StallCount; Result.LongestStall=FMath::Max(Result.LongestStall,Part.LongestStall);
        for (const auto& Share : Part.Activity) Result.Activity.FindOrAdd(Share.Key)+=Share.Value;
        for (const auto& Share : Part.Intent) Result.Intent.FindOrAdd(Share.Key)+=Share.Value;
        for (const auto& Bot : Entry.Value.Bots) Seen.Add(Bot.Key);
    }
    Result.Bots=Seen.Num();
    return Result;
}

TArray<FString> FQuakeTrainingSummary::RankedMaps() const
{
    TArray<FString> Names=MapOrder;
    const auto Fault=[this](const FString& Name)
    {
        const FMapTotals* Entry=Maps.Find(Name);
        if (!Entry) return TPair<double,double>(0.0,0.0);
        const FTotals Part=Aggregate(*Entry);
        return TPair<double,double>(Part.AliveSeconds>0 ? Part.StillSeconds/Part.AliveSeconds : -1.0,Part.LongestStall);
    };
    Names.Sort([&Fault](const FString& A,const FString& B)
    {
        const TPair<double,double> Left=Fault(A),Right=Fault(B);
        return Left.Key!=Right.Key ? Left.Key>Right.Key : Left.Value>Right.Value;
    });
    return Names;
}

FString FQuakeTrainingSummary::BuildReport() const
{
    const FTotals Total=Aggregate();
    FString Text;
    const auto Line=[&Text](const FString& Value) { Text+=Value; Text+=TEXT("\n"); };
    Line(TEXT("Quake bot training report"));
    Line(FString::Printf(TEXT("session   %s"),*Session));
    Line(FString::Printf(TEXT("started   %s; written %s"),*StartedUtc,*FDateTime::UtcNow().ToIso8601()));
    FString Options;
    for (const auto& Pair : Settings)
    {
        if (!Options.IsEmpty()) Options+=TEXT("; ");
        Options+=FString::Printf(TEXT("%s %s"),*Pair.Key,*Pair.Value);
    }
    Line(FString::Printf(TEXT("settings  %s"),*Options));
    Line(FString::Printf(TEXT("sampled   %s of play across %d map(s) and %d bot(s); %s of bot time, %d samples"),
        *Duration(Total.Seconds),MapOrder.Num(),Total.Bots,*Duration(Total.BotSeconds),Samples));
    Line(TEXT("note      the raw trace segments beside this file keep only the last hour of play;"));
    Line(TEXT("          these totals cover the whole session. Times are Quake game seconds."));
    Line(TEXT(""));
    Line(TEXT("session totals"));
    Line(FString::Printf(TEXT("  still for no reason      %s of alive time; %d run(s) over %.0fs, longest %.1fs"),
        *Percent(Total.StillSeconds,Total.AliveSeconds),Total.StallCount,StallFloor,Total.LongestStall));
    Line(FString::Printf(TEXT("  still with a reason      %s (camping, waiting for a device or pickup, or intermission)"),
        *Percent(Total.HeldSeconds,Total.AliveSeconds)));
    Line(FString::Printf(TEXT("  average speed            %.0f units per second while alive"),
        Total.AliveSeconds>0 ? Total.SpeedSeconds/Total.AliveSeconds : 0.0));
    Line(FString::Printf(TEXT("  plans that found nothing %d (%s per bot-minute alive)"),
        Total.FailedPlans,*PerMinute(Total.FailedPlans,Total.AliveSeconds)));
    Line(FString::Printf(TEXT("  routes abandoned stuck   %d (%s per bot-minute alive)"),
        Total.StuckRoutes,*PerMinute(Total.StuckRoutes,Total.AliveSeconds)));
    Line(FString::Printf(TEXT("  confinement frames       %d"),Total.Confinement));
    Line(FString::Printf(TEXT("  intent changes           %d (%s per bot-minute alive)"),
        Total.Transitions,*PerMinute(Total.Transitions,Total.AliveSeconds)));
    Line(FString::Printf(TEXT("  deaths                   %d (%d while underwater)"),Total.Deaths,Total.DeathsUnderwater));
    Line(FString::Printf(TEXT("  time in liquid           %s of alive time"),*Percent(Total.WaterSeconds,Total.AliveSeconds)));
    Line(FString::Printf(TEXT("  time by intent           %s"),*Shares(Total.Intent,Total.BotSeconds,12)));
    Line(FString::Printf(TEXT("  time by activity         %s"),*Shares(Total.Activity,Total.BotSeconds,12)));
    Line(TEXT(""));
    Line(TEXT("maps, worst first by stillness with no reason"));
    Line(TEXT("  map          visits   played    still%    longest   fail/bot-min  stuck/bot-min  deaths  speed"));
    for (const FString& Name : RankedMaps())
    {
        const FMapTotals* Entry=Maps.Find(Name);
        if (!Entry) continue;
        const FTotals Part=Aggregate(*Entry);
        Line(FString::Printf(TEXT("  %-12s %6d %8s %9s %10.1f %14s %14s %7d %6.0f"),
            *Name,Entry->Rounds,*Duration(Part.Seconds),*Percent(Part.StillSeconds,Part.AliveSeconds),
            Part.LongestStall,*PerMinute(Part.FailedPlans,Part.AliveSeconds),*PerMinute(Part.StuckRoutes,Part.AliveSeconds),
            Part.Deaths,Part.AliveSeconds>0 ? Part.SpeedSeconds/Part.AliveSeconds : 0.0));
    }
    Line(TEXT(""));
    Line(FString::Printf(TEXT("longest stalls with no reason (worst %d of %d kept)"),
        FMath::Min(ReportedStalls,Stalls.Num()),Stalls.Num()));
    TArray<FStall> Worst=Stalls;
    Worst.Sort([](const FStall& A,const FStall& B) { return A.Seconds>B.Seconds; });
    for (int32 Index=0; Index<Worst.Num() && Index<ReportedStalls; ++Index)
    {
        const FStall& Stall=Worst[Index];
        Line(FString::Printf(TEXT("  %-10s bot %d %-16s %5.1fs from game time %.1f at %.0f %.0f %.0f"),
            *Stall.Map,Stall.Entity-1,*Stall.Name,Stall.Seconds,Stall.GameTime,
            Stall.Origin.X,Stall.Origin.Y,Stall.Origin.Z));
        Line(FString::Printf(TEXT("             doing \"%s\"; intent %s; last plan: %s"),
            *Stall.Activity,*Stall.Intent,Stall.Plan.IsEmpty() ? TEXT("not recorded") : *Stall.Plan));
    }
    if (Worst.IsEmpty()) Line(TEXT("  none; every bot kept moving or had a reason to stop"));
    Line(TEXT(""));
    Line(TEXT("what planning concluded, most frequent first (successes and failures)"));
    for (const auto& Pair : Ranked(PlanResults,24)) Line(FString::Printf(TEXT("  %6d  %s"),Pair.Value,*Pair.Key));
    if (PlanResults.IsEmpty()) Line(TEXT("  none recorded"));
    if (DroppedPlanResults>0) Line(FString::Printf(TEXT("  %6d  (further kinds beyond the kept %d)"),DroppedPlanResults,KeptPlanResults));
    Line(TEXT(""));
    Line(TEXT("bots"));
    TMap<int32,FBot> Roster;
    for (const auto& Entry : Maps)
        for (const auto& Pair : Entry.Value.Bots)
        {
            FBot& Bot=Roster.FindOrAdd(Pair.Key);
            if (!Pair.Value.Name.IsEmpty()) Bot.Name=Pair.Value.Name;
            Bot.AliveSeconds+=Pair.Value.AliveSeconds; Bot.StillSeconds+=Pair.Value.StillSeconds;
            Bot.SpeedSeconds+=Pair.Value.SpeedSeconds; Bot.Deaths+=Pair.Value.Deaths;
            Bot.LongestStall=FMath::Max(Bot.LongestStall,Pair.Value.LongestStall);
            Bot.FailedPlans.Total+=Pair.Value.FailedPlans.Total;
            Bot.Frags+=Pair.Value.Frags;
            for (const auto& Share : Pair.Value.Weapon) Bot.Weapon.FindOrAdd(Share.Key)+=Share.Value;
        }
    TArray<int32> Entities; Roster.GetKeys(Entities); Entities.Sort();
    for (int32 Entity : Entities)
    {
        const FBot& Bot=Roster[Entity];
        Line(FString::Printf(TEXT("  bot %-2d %-16s still %7s longest %5.1fs deaths %4d frags %5.0f speed %4.0f"),
            Entity-1,*Bot.Name,*Percent(Bot.StillSeconds,Bot.AliveSeconds),Bot.LongestStall,Bot.Deaths,Bot.Frags,
            Bot.AliveSeconds>0 ? Bot.SpeedSeconds/Bot.AliveSeconds : 0.0));
    }
    TMap<FString,double> Weapons;
    for (const auto& Entry : Roster) for (const auto& Share : Entry.Value.Weapon) Weapons.FindOrAdd(WeaponName(Share.Key))+=Share.Value;
    Line(FString::Printf(TEXT("  weapon carried           %s"),*Shares(Weapons,Total.AliveSeconds,12)));
    Line(TEXT(""));
    Line(TEXT("marks and results"));
    for (const FString& Note : Notes)
    {
        TArray<FString> Fields; Note.ParseIntoArray(Fields,TEXT("\t"),false);
        if (Fields.Num()<4) continue;
        Line(FString::Printf(TEXT("  %-8s %-10s t %8s  %s"),*Fields[0],*Fields[1],*Fields[2],*Fields[3]));
    }
    if (Notes.IsEmpty()) Line(TEXT("  none"));
    return Text;
}

TSharedRef<FJsonObject> FQuakeTrainingSummary::BuildSummary() const
{
    const FTotals Total=Aggregate();
    auto Root=MakeShared<FJsonObject>();
    Root->SetNumberField(TEXT("schema"),1);
    Root->SetStringField(TEXT("session"),Session);
    Root->SetStringField(TEXT("started_utc"),StartedUtc);
    Root->SetStringField(TEXT("written_utc"),FDateTime::UtcNow().ToIso8601());
    Root->SetStringField(TEXT("units"),TEXT("Quake game seconds and map units; totals survive raw trace rotation"));
    Root->SetNumberField(TEXT("still_speed"),StillSpeed);
    Root->SetNumberField(TEXT("stall_floor_seconds"),StallFloor);
    Root->SetNumberField(TEXT("samples"),Samples);
    auto Options=MakeShared<FJsonObject>();
    for (const auto& Pair : Settings) Options->SetStringField(Pair.Key,Pair.Value);
    Root->SetObjectField(TEXT("settings"),Options);
    const auto Describe=[](const FTotals& Part)
    {
        auto Object=MakeShared<FJsonObject>();
        Object->SetNumberField(TEXT("seconds"),Rounded(Part.Seconds));
        Object->SetNumberField(TEXT("bot_seconds"),Rounded(Part.BotSeconds));
        Object->SetNumberField(TEXT("alive_seconds"),Rounded(Part.AliveSeconds));
        Object->SetNumberField(TEXT("still_seconds"),Rounded(Part.StillSeconds));
        Object->SetNumberField(TEXT("explained_still_seconds"),Rounded(Part.HeldSeconds));
        Object->SetNumberField(TEXT("liquid_seconds"),Rounded(Part.WaterSeconds));
        Object->SetNumberField(TEXT("stalls"),Part.StallCount);
        Object->SetNumberField(TEXT("longest_stall_seconds"),Rounded(Part.LongestStall));
        Object->SetNumberField(TEXT("average_speed"),Part.AliveSeconds>0 ? Rounded(Part.SpeedSeconds/Part.AliveSeconds) : 0);
        Object->SetNumberField(TEXT("deaths"),Part.Deaths);
        Object->SetNumberField(TEXT("deaths_underwater"),Part.DeathsUnderwater);
        Object->SetNumberField(TEXT("intent_changes"),Part.Transitions);
        Object->SetNumberField(TEXT("stuck_routes"),Part.StuckRoutes);
        Object->SetNumberField(TEXT("failed_plans"),Part.FailedPlans);
        Object->SetNumberField(TEXT("confinement_frames"),Part.Confinement);
        Object->SetNumberField(TEXT("bots"),Part.Bots);
        SetShares(Object,TEXT("intent_seconds"),Part.Intent);
        SetShares(Object,TEXT("activity_seconds"),Part.Activity);
        return Object;
    };
    Root->SetObjectField(TEXT("totals"),Describe(Total));
    TArray<TSharedPtr<FJsonValue>> MapValues;
    for (const FString& Name : RankedMaps())
    {
        const FMapTotals* Entry=Maps.Find(Name);
        if (!Entry) continue;
        auto Object=Describe(Aggregate(*Entry));
        Object->SetStringField(TEXT("map"),Name);
        Object->SetNumberField(TEXT("visits"),Entry->Rounds);
        TArray<TSharedPtr<FJsonValue>> BotValues;
        TArray<int32> Entities; Entry->Bots.GetKeys(Entities); Entities.Sort();
        for (int32 Entity : Entities)
        {
            const FBot& Bot=Entry->Bots[Entity];
            auto Value=MakeShared<FJsonObject>();
            Value->SetNumberField(TEXT("entity"),Entity);
            Value->SetNumberField(TEXT("bot"),Entity-1);
            Value->SetStringField(TEXT("name"),Bot.Name);
            Value->SetNumberField(TEXT("seconds"),Rounded(Bot.Seconds));
            Value->SetNumberField(TEXT("alive_seconds"),Rounded(Bot.AliveSeconds));
            Value->SetNumberField(TEXT("still_seconds"),Rounded(Bot.StillSeconds));
            Value->SetNumberField(TEXT("explained_still_seconds"),Rounded(Bot.HeldSeconds));
            Value->SetNumberField(TEXT("moving_seconds"),Rounded(Bot.MovingSeconds));
            Value->SetNumberField(TEXT("liquid_seconds"),Rounded(Bot.WaterSeconds));
            Value->SetNumberField(TEXT("stalls"),Bot.StallCount);
            Value->SetNumberField(TEXT("longest_stall_seconds"),Rounded(Bot.LongestStall));
            Value->SetNumberField(TEXT("average_speed"),Bot.AliveSeconds>0 ? Rounded(Bot.SpeedSeconds/Bot.AliveSeconds) : 0);
            Value->SetNumberField(TEXT("deaths"),Bot.Deaths);
            Value->SetNumberField(TEXT("deaths_underwater"),Bot.DeathsUnderwater);
            Value->SetNumberField(TEXT("frags"),Bot.Frags);
            Value->SetNumberField(TEXT("intent_changes"),Bot.Transitions.Total);
            Value->SetNumberField(TEXT("stuck_routes"),Bot.StuckRoutes.Total);
            Value->SetNumberField(TEXT("failed_plans"),Bot.FailedPlans.Total);
            Value->SetNumberField(TEXT("confinement_frames"),Bot.Confinement.Total);
            SetShares(Value,TEXT("intent_seconds"),Bot.Intent);
            SetShares(Value,TEXT("activity_seconds"),Bot.Activity);
            auto Carried=MakeShared<FJsonObject>();
            for (const auto& Share : Bot.Weapon) Carried->SetNumberField(WeaponName(Share.Key),Rounded(Share.Value));
            Value->SetObjectField(TEXT("weapon_seconds"),Carried);
            BotValues.Add(MakeShared<FJsonValueObject>(Value));
        }
        Object->SetArrayField(TEXT("bots_detail"),BotValues);
        MapValues.Add(MakeShared<FJsonValueObject>(Object));
    }
    Root->SetArrayField(TEXT("maps"),MapValues);
    TArray<TSharedPtr<FJsonValue>> StallValues;
    TArray<FStall> Worst=Stalls;
    Worst.Sort([](const FStall& A,const FStall& B) { return A.Seconds>B.Seconds; });
    for (const FStall& Stall : Worst)
    {
        auto Value=MakeShared<FJsonObject>();
        Value->SetStringField(TEXT("map"),Stall.Map);
        Value->SetNumberField(TEXT("entity"),Stall.Entity);
        Value->SetNumberField(TEXT("bot"),Stall.Entity-1);
        Value->SetStringField(TEXT("name"),Stall.Name);
        Value->SetNumberField(TEXT("game_time"),Rounded(Stall.GameTime));
        Value->SetNumberField(TEXT("seconds"),Rounded(Stall.Seconds));
        Value->SetArrayField(TEXT("origin"),VectorField(Stall.Origin));
        Value->SetStringField(TEXT("activity"),Stall.Activity);
        Value->SetStringField(TEXT("intent"),Stall.Intent);
        Value->SetStringField(TEXT("last_plan"),Stall.Plan);
        StallValues.Add(MakeShared<FJsonValueObject>(Value));
    }
    Root->SetArrayField(TEXT("worst_stalls"),StallValues);
    auto Results=MakeShared<FJsonObject>();
    for (const auto& Pair : PlanResults) Results->SetNumberField(Pair.Key,Pair.Value);
    if (DroppedPlanResults>0) Results->SetNumberField(TEXT("(further kinds not kept)"),DroppedPlanResults);
    Root->SetObjectField(TEXT("plan_results"),Results);
    TArray<TSharedPtr<FJsonValue>> NoteValues;
    for (const FString& Note : Notes)
    {
        TArray<FString> Fields; Note.ParseIntoArray(Fields,TEXT("\t"),false);
        if (Fields.Num()<4) continue;
        auto Value=MakeShared<FJsonObject>();
        Value->SetStringField(TEXT("kind"),Fields[0]);
        Value->SetStringField(TEXT("map"),Fields[1]);
        Value->SetNumberField(TEXT("game_time"),FCString::Atod(*Fields[2]));
        Value->SetStringField(TEXT("note"),Fields[3]);
        NoteValues.Add(MakeShared<FJsonValueObject>(Value));
    }
    Root->SetArrayField(TEXT("notes"),NoteValues);
    return Root;
}

bool FQuakeTrainingSummary::Write()
{
    if (!IsActive()) return false;
    LastWrite=FPlatformTime::Seconds();
    FString Text;
    FJsonSerializer::Serialize(BuildSummary(),TJsonWriterFactory<TCHAR,TPrettyJsonPrintPolicy<TCHAR>>::Create(&Text));
    if (!FFileHelper::SaveStringToFile(Text,*(Directory/SummaryName()),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
        !FFileHelper::SaveStringToFile(BuildReport(),*(Directory/ReportName()),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        Error=TEXT("cannot write the training report");
        UE_LOG(LogTemp,Warning,TEXT("Training summary not written: %s"),*Directory);
        return false;
    }
    Error.Reset();
    return true;
}

FString FQuakeTrainingSummary::Describe() const
{
    if (!IsActive()) return TEXT("No training session is being summarised.");
    const FTotals Total=Aggregate();
    return FString::Printf(TEXT("%s of play across %d map(s), %d bot(s).\nStill for no reason %s of alive time; longest %.1fs.\nPlans that found nothing %d; routes abandoned stuck %d; deaths %d."),
        *Duration(Total.Seconds),MapOrder.Num(),Total.Bots,*Percent(Total.StillSeconds,Total.AliveSeconds),
        Total.LongestStall,Total.FailedPlans,Total.StuckRoutes,Total.Deaths);
}
