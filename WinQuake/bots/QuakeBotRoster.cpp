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
#include "QuakeBotRoster.h"
#include "QuakeCUserMove.h"
#include "QuakeBotBrain.h"
#include "QuakeBotCharacters.h"
#include "QuakeBotTrial.h"
#include "QuakeCGameWorld.h"
#include "QuakeCMapWorld.h"
#include "QuakeCServer.h"
#include "QuakeLimits.h"
#include "QuakeClient.h"
#include "Misc/DefaultValueHelper.h"
#include "QuakeBotDebug.h"
#include "QuakeCvars.h"
#include "QuakePak.h"
#include "Serialization/MemoryWriter.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

namespace
{
    // -QuakeBotDemos=<directory> records a NetQuake demo of every bot's view, at
    // -QuakeBotDemoRate=<frames per second> (20 by default, a dedicated server's
    // tick and the rate of most recorded human demos; 0 records every frame).
    // A relative directory is under Saved.
    bool BotDemoSettings(FString& Directory, float& Interval)
    {
        if (!FParse::Value(FCommandLine::Get(), TEXT("QuakeBotDemos="), Directory) || Directory.IsEmpty()) return false;
        if (FPaths::IsRelative(Directory)) Directory = FPaths::ProjectSavedDir() / Directory;
        float Rate = 20.f;
        FParse::Value(FCommandLine::Get(), TEXT("QuakeBotDemoRate="), Rate);
        Interval = FMath::IsFinite(Rate) && Rate > 0.f ? 1.f / Rate : 0.f;
        return true;
    }

    FString DemoFileName(const FString& Name)
    {
        FString Plain;
        for (const TCHAR Char : Name)
        {
            const TCHAR Glyph = static_cast<TCHAR>(Char & 127);
            if (FChar::IsAlnum(Glyph)) Plain.AppendChar(Glyph);
        }
        return Plain.IsEmpty() ? TEXT("bot") : Plain;
    }

    FString NameFor(int32 Character) { return FQuakeBotCharacters::Get(Character).Name; }
    // -QuakeBotStyleOverride=Knob=value[,Knob=value] sets knobs for every bot,
    // so a measurement can hold the rest of a style fixed and move one knob.
    FQuakeBotStyle StyleFor(int32 Character,int32 Entity)
    {
        // The character's style now: evolved over its career, or its seed.
        FQuakeBotCharacters& Characters=FQuakeBotCharacters::Instance();
        // Replaying a training checkpoint can exclude unfinished trials
        // without rewriting the career or losing progress on its next run.
        const bool bSettled=FParse::Param(FCommandLine::Get(),TEXT("QuakeBotSettled"));
        FQuakeBotStyle Style=Characters.StyleOf(Character,!bSettled);
        // -QuakeBotStyleHalf=a|b: that half plays the style each character has
        // settled on and the other half its seed, so an evolved character can
        // be set against its own seed in the same matches.
        FString Half;
        if (FParse::Value(FCommandLine::Get(),TEXT("QuakeBotStyleHalf="),Half))
            Style=FQuakeBotTrial::PlaysEvolvedStyle(Entity) ? Characters.StyleOf(Character,false) : FQuakeBotCharacters::Get(Character).Seed;
        FString Text;
        if (!FParse::Value(FCommandLine::Get(),TEXT("QuakeBotStyleOverride="),Text,false)) return Style;
        TArray<FString> Pairs; Text.ParseIntoArray(Pairs,TEXT(","));
        for (const FString& Pair : Pairs)
        {
            FString Knob,Value;
            if (!Pair.Split(TEXT("="),&Knob,&Value)) continue;
            const float Number=FMath::Clamp(FCString::Atof(*Value),0.f,1.f);
            if (Knob==TEXT("Aggression")) Style.Aggression=Number;
            else if (Knob==TEXT("Patience")) Style.Patience=Number;
            else if (Knob==TEXT("Range")) Style.Range=Number;
            else if (Knob==TEXT("RocketTaste")) Style.RocketTaste=Number;
        }
        return Style;
    }

    float FieldOf(FQuakeCServer& Server,int32 Entity,const TCHAR* Name)
    {
        FQuakeCDefinition Field; uint32 Word=0; float Value=0.f; FString Ignored;
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,1,&Word,Ignored)) return 0.f;
        FMemory::Memcpy(&Value,&Word,4);
        return FMath::IsFinite(Value) ? Value : 0.f;
    }

    // The last palette row a player can wear without glowing: see FQuakeBotRoster::ColorsFor.
    constexpr int32 LastWearableColor = 13;

    // Measured against this data's program, which follows id 1.06: a point is
    // offered when `findradius(spot.origin + '0 0 32', 32)` holds no player,
    // measured to each player's bounding-box centre, skipping anything whose
    // solid field is SOLID_NOT, a corpse included; otherwise the program falls
    // back to the point it used last and the arrival telefrags whoever is on it.
    // Observed joins took the points in that scan's rotation, one point per
    // join, and skipped only the point the idle human stood on.
    constexpr double OfferedProbeHeight = 32.0;
    constexpr double OfferedProbeRadius = 32.0;
    // Passing that test is not the same as arriving safely. The spawn's
    // teledeath is the player hull grown by a unit, so it reaches about 33 units
    // sideways from the point, while the ball the program probes sits 32 units
    // up and misses a player standing a little over 16 units away. It then
    // lasts 0.2 seconds and kills anyone who walks into it, which at Quake's
    // 320 units a second is another 64 units of approach. A bot is therefore
    // released only toward a point no player is within this far of, which
    // covers the reach and part of the approach. Covering all of it needs 96,
    // and on DM3's six points that was unreachable often enough to hold a full
    // roster back for six seconds, so an approach from beyond this is left to
    // the chance that the runner turns aside.
    constexpr double TeledeathClearance = 64.0;
    // A point covered this long is treated as one that will not come free: the
    // bot joins anyway and takes stock Quake's telefrag rather than never
    // arriving. Bots are rarely still, so a real wait is a second or so.
    constexpr float SpawnWaitPatience = 5.f;
}

struct FQuakeBotRoster::FAutoTrainingCoverage
{
    struct FGoal
    {
        FVector Floor;
        int32 Node=INDEX_NONE,PickupSource=INDEX_NONE;
    };

    FQuakeAutoTrainingCoverage::FStats Previous,Stats;
    TArray<FGoal> Goals;
    TBitArray<> Visited,ImportedWalks,SavedWalks;
    TMap<int32,FVector> LastPosition;
    float CaptureTime=0.f,NextSample=0.f,NextFocus=0.f;
    int32 FocusCursor=0;
};

int32 FQuakeBotRoster::ColorsFor(int32 Index)
{
    const int32 Wrapped = Index % LastWearableColor;
    return ((Wrapped + 1) << 4) | ((Wrapped * 3) % LastWearableColor + 1);
}

FQuakeBotRoster::FQuakeBotRoster(FQuakeCGameWorld& InGame) : Game(InGame) {}
FQuakeBotRoster::~FQuakeBotRoster() { FString Ignored; Stop(Ignored); }

void FQuakeBotRoster::EnableAutoTrainingCoverage(const FQuakeAutoTrainingCoverage::FStats& Previous)
{
    AutoTrainingCoverage=MakeUnique<FAutoTrainingCoverage>();
    AutoTrainingCoverage->Previous=Previous;
}

FQuakeAutoTrainingCoverage::FStats FQuakeBotRoster::GetAutoTrainingCoverage() const
{
    if (!AutoTrainingCoverage) return {};
    auto Stats=AutoTrainingCoverage->Stats;
    for (TConstSetBitIterator<> It(AutoTrainingCoverage->Visited); It; ++It) Stats.VerifiedGoals.Add(It.GetIndex());
    Stats.Verified=Stats.VerifiedGoals.Num();
    return Stats;
}

FQuakeAutoTrainingCoverage::FStats FQuakeBotRoster::FinishAutoTrainingCoverage(TArray<FQuakeAutoTrainingCoverage::FLink>& OutLinks)
{
    OutLinks.Reset();
    if (!AutoTrainingCoverage) return {};
    SaveMemory();
    const auto& Coverage=*AutoTrainingCoverage;
    const auto& Walks=SharedNavigation.GetScoutedWalks(Graph);
    const bool bSaveRemainsValid=bMemoryReady && MemoryClearEpoch==FQuakeBotNavMemory::GetClearEpoch(MemoryIdentity.MapName);
    for (int32 I=0; I<Walks.Num(); ++I)
    {
        const auto& Walk=Walks[I];
        if (Walk.Traversals==0 || (Coverage.ImportedWalks.IsValidIndex(I) && Coverage.ImportedWalks[I])) continue;
        const bool bSaved=bSaveRemainsValid && Coverage.SavedWalks.IsValidIndex(I) && Coverage.SavedWalks[I];
        OutLinks.Add({Graph.GetNodes()[Walk.From].Origin,Graph.GetNodes()[Walk.To].Origin,
            Walk.Traversals,Walk.Kind==EQuakeBotNavTraversal::Swim,bSaved});
    }
    auto Stats=GetAutoTrainingCoverage();
    DisableAutoTrainingCoverage();
    return Stats;
}

void FQuakeBotRoster::DisableAutoTrainingCoverage()
{
    AutoTrainingCoverage.Reset();
    SharedNavigation.SetAutoTrainingGoals(0);
}
bool FQuakeBotRoster::GetDebugLines(int32 Entity,TArray<FString>& Out) const
{
    Out.Reset();
    FQuakeBotDebugSnapshot Snapshot;
    if (!GetDebugSnapshot(Entity,Snapshot)) return false;
    Out=MoveTemp(Snapshot.Lines);
    return true;
}
bool FQuakeBotRoster::GetDebugSnapshot(int32 Entity,FQuakeBotDebugSnapshot& Out,bool bDetails) const
{
    Out = FQuakeBotDebugSnapshot();
    const int32 Index = Entity - 2;
    // A bot waiting for a free spawn point holds no client to describe.
    if (Index >= JoinedClients) return false;
    if (!Clients.IsValidIndex(Index) || !Clients[Index] || !Clients[Index]->GetDebugSnapshot(Out,bDetails)) return false;
    if (bDetails && Out.bAlive)
    {
        int32 Swims=0;
        for (const auto& Walk : SharedNavigation.GetScoutedWalks(Graph)) if (Walk.Kind==EQuakeBotNavTraversal::Swim) ++Swims;
        Out.Lines.Add(FString::Printf(TEXT("memory %d learning %s | %s | loaded %d routes, %d swim links, %d local nodes"),
            static_cast<int32>(MemorySettings.Mode),MemorySettings.bLearning ? TEXT("on") : TEXT("off"),*MemoryStatus,
            LoadedWalks,Swims,Graph.GetNodes().Num()-BaseNodeCount));
    }
    return true;
}
#if WITH_DEV_AUTOMATION_TESTS
FString FQuakeBotRoster::DescribeLastDecision(int32 Entity) const
{
    const int32 Index=Entity-2;
    return Clients.IsValidIndex(Index) ? Clients[Index]->DescribeLastDecision() : FString();
}
float FQuakeBotRoster::GetSkillOverride(int32 Entity) const
{
    const int32 Index=Entity-2;
    return Clients.IsValidIndex(Index) ? Clients[Index]->GetSkillOverride() : -1.f;
}
bool FQuakeBotRoster::GetStyle(int32 Entity,FQuakeBotStyle& Out) const
{
    const int32 Index=Entity-2;
    if (!Clients.IsValidIndex(Index)) return false;
    Out=Clients[Index]->GetStyle();
    return true;
}
bool FQuakeBotRoster::GetCampStats(int32 Entity,int32& Attempts,int32& Routes,int32& Visits,bool& bHolding) const
{
    const int32 Index=Entity-2;
    if (!Clients.IsValidIndex(Index)) return false;
    Attempts=Clients[Index]->GetCampAttempts(); Routes=Clients[Index]->GetCampRoutesStarted();
    Visits=Clients[Index]->GetCampVisits(); bHolding=Clients[Index]->IsCamping();
    return true;
}
double FQuakeBotRoster::GetCampPlanMaxMs(int32 Entity) const
{
    const int32 Index=Entity-2;
    return Clients.IsValidIndex(Index) ? Clients[Index]->GetCampPlanMaxMs() : 0.0;
}
#endif

bool FQuakeBotRoster::ParseCount(const FString& Text,int32& Out,FString& Error)
{
    int32 Count=0; Error.Reset();
    if (!FDefaultValueHelper::ParseInt(*Text,Count) || Count<0 || Count>FQuakeLimits::MaxBots)
    { Error=FString::Printf(TEXT("QuakeNativeBots must be an integer between 0 and %d"),FQuakeLimits::MaxBots); return false; }
    Out=Count; return true;
}

bool FQuakeBotRoster::ParseSkills(const FString& Text,int32 Count,TArray<float>& Out,FString& Error)
{
    Error.Reset(); TArray<FString> Parts; Text.ParseIntoArray(Parts,TEXT(","),false); TArray<float> Parsed;
    if (Count<1 || Count>FQuakeLimits::MaxBots || Parts.IsEmpty() || Parts.Num()>Count)
    { Error=TEXT("Native bot skills require one to fifteen values, no more than the bot count"); return false; }
    for (const FString& Part : Parts)
    {
        float Value=0.f;
        if (Part.IsEmpty() || !FDefaultValueHelper::ParseFloat(Part,Value) || !FMath::IsFinite(Value) || Value<0.f || Value>3.f)
        { Error=TEXT("Each native bot skill must be a number from 0 to 3"); return false; }
        Parsed.Add(Value);
    }
    Out=MoveTemp(Parsed); return true;
}

bool FQuakeBotRoster::Start(const FString& MapName,int32 Count,FString& Error,TConstArrayView<float> Skills,bool bForceGenerated)
{
    Error.Reset(); FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Game.IsActive() || !Map || !Server || !Map->GetTrace() || !Clients.IsEmpty() || IsGenerating() ||
        Count<1 || Count>FQuakeLimits::MaxBots || Count>=Server->GetMaxClients())
    { Error=TEXT("Native bot roster requires enough reserved client slots"); return false; }
    if (Skills.Num()>Count) { Error=TEXT("More native bot skills than bots"); return false; }
    for (float Skill : Skills)
        if (!FMath::IsFinite(Skill) || (Skill<0.f && Skill!=-1.f) || Skill>3.f) { Error=TEXT("Invalid native bot skill"); return false; }
    MemorySettings=FQuakeBotNavMemorySettings::Capture();
#if WITH_DEV_AUTOMATION_TESTS
    if (TestMemorySettings.IsSet()) MemorySettings=TestMemorySettings.GetValue();
#endif
    SlotCharacters.Reset(); RecordKills.Reset(); RecordDeaths.Reset(); RecordTime.Reset();
    MemoryIdentity={}; MemoryIdentity.MapName=MapName.ToLower();
    MemoryClearEpoch=FQuakeBotNavMemory::GetClearEpoch(MapName); SavedRevision=0; LoadedWalks=0; bMemoryReady=false;
    ScoutCursor=0; bSurveyExhausted=false; NextScoutTime=0.f; NextSaveTime=0.f;
    RuntimeScoutWalks=GlobalScoutWalks=RuntimeScoutNodes=0;
    if (AutoTrainingCoverage) AutoTrainingCoverage->CaptureTime=Server->GetTime()+.5f;
    // sv_botnavfiles 0 makes every map's navigation at load, file or not.
    if (FQuakeCvars::Get().GetFloat(TEXT("sv_botnavfiles"),1.f)==0.f) bForceGenerated=true;
    if (bForceGenerated || !Graph.LoadForMap(MapName,*Map->GetTrace(),Fit,Error,Server))
    {
        if (!Error.IsEmpty() && !Error.StartsWith(TEXT("No navigation data")))
            UE_LOG(LogTemp,Display,TEXT("Bot navigation file for %s refused (%s); making it at load"),*MapName,*Error);
        // Let delayed QuakeC spawn thinks establish pickups and triggers before
        // capturing the immutable worker inputs. No world object crosses threads.
        GenerationState=EGenerationState::Waiting; GenerationMap=MapName; GenerationCount=Count;
        GenerationSkills.Reset(); for (float Skill : Skills) GenerationSkills.Add(Skill);
        GenerationCaptureTime=Server->GetTime()+.5f; Error.Reset();
        FQuakeClient::Get().Print(TEXT("Generating bot navigation for this map...\n"));
        return true;
    }
    return StartClients(Count,Skills,Error);
}

bool FQuakeBotRoster::CaptureSpawnSpots(FString& Error)
{
    SpawnSpots.Reset();
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Server) { Error=TEXT("Native bot roster lost its game world"); return false; }
    FQuakeCEntityHost& Host=Server->GetHost(); const FQuakeCProgram& Program=Server->GetProgram();
    // Only a deathmatch chooses among these points. A cooperative or
    // single-player game sends everyone to the same start, so there is nothing
    // to wait for there and an empty list keeps joins immediate.
    float Deathmatch=0.f; const int32 DeathmatchGlobal=Program.FindGlobal(TEXT("deathmatch"));
    if (DeathmatchGlobal<0 || !Server->GetRuntime().GetFloat(DeathmatchGlobal,Deathmatch) || Deathmatch==0.f) return true;
    FQuakeCDefinition Class,Origin;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("origin"),Origin))
    { Error=TEXT("Deathmatch spawn points require entity classes and positions"); return false; }
    for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 NameWord=0;
        if (!Host.ReadEntityField(Entity,Class.Offset,1,&NameWord,Error)) return false;
        if (NameWord>MAX_int32) { Error=TEXT("Invalid deathmatch spawn point class"); return false; }
        if (Server->GetRuntime().GetString(static_cast<int32>(NameWord))!=TEXT("info_player_deathmatch")) continue;
        uint32 Words[3]; float Values[3];
        if (!Host.ReadEntityField(Entity,Origin.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values));
        const FVector Position(Values[0],Values[1],Values[2]);
        if (Position.ContainsNaN() || Position.GetAbsMax()>1000000.0)
        { Error=TEXT("Invalid deathmatch spawn point position"); return false; }
        SpawnSpots.Add(Position);
    }
    return true;
}

bool FQuakeBotRoster::IsJoinSafe(bool& bSafe,FString& Error) const
{
    // A map with no deathmatch point gives the program nothing to choose
    // between, so there is nothing to wait for.
    bSafe=true;
    if (SpawnSpots.IsEmpty()) return true;
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Server) { Error=TEXT("Native bot roster lost its game world"); return false; }
    FQuakeCEntityHost& Host=Server->GetHost(); const FQuakeCProgram& Program=Server->GetProgram();
    FQuakeCDefinition Class,Origin,Mins,Maxs,Solid;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("origin"),Origin) ||
        !Program.FindField(TEXT("mins"),Mins) || !Program.FindField(TEXT("maxs"),Maxs) || !Program.FindField(TEXT("solid"),Solid))
    { Error=TEXT("Spawn point occupancy requires player bounds and solidity"); return false; }
    auto Vector=[&](int32 Entity,const FQuakeCDefinition& Field,FVector& Value) {
        uint32 Words[3]; float Values[3];
        if (!Host.ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values));
        Value=FVector(Values[0],Values[1],Values[2]);
        if (Value.ContainsNaN() || Value.GetAbsMax()>1000000.0) { Error=TEXT("Invalid player bounds"); return false; }
        return true;
    };
    // Only a client edict is ever classed "player", and an unoccupied reserved
    // slot reads a zero solid field, which findradius skips along with corpses.
    // What the program would count and what can actually hurt an arrival are
    // not the same list. Only a living player can be telefragged, so only one
    // of those needs the clearance; a corpse or a spectator is neither harmed
    // nor harmful, and treating them as hazards held a roster back for fifteen
    // seconds. What their spawn leaves behind is another matter, below.
    TArray<FVector,TInlineAllocator<FQuakeLimits::MaxPlayers>> Centres,Hazards;
    for (int32 Entity=1; Entity<=Server->GetMaxClients(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 SolidWord=0,NameWord=0; float Solidity=0.f;
        if (!Host.ReadEntityField(Entity,Solid.Offset,1,&SolidWord,Error) ||
            !Host.ReadEntityField(Entity,Class.Offset,1,&NameWord,Error)) return false;
        FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity));
        if (!FMath::IsFinite(Solidity)) { Error=TEXT("Invalid player solidity"); return false; }
        if (NameWord>MAX_int32) continue;
        if (Server->GetRuntime().GetString(static_cast<int32>(NameWord))!=TEXT("player")) continue;
        FVector Position,Low,High;
        if (!Vector(Entity,Origin,Position) || !Vector(Entity,Mins,Low) || !Vector(Entity,Maxs,High)) return false;
        if (Solidity==0.f) continue;
        const FVector Centre=Position+(Low+High)*0.5;
        Centres.Add(Centre); Hazards.Add(Centre);
    }
    // A live teledeath is the thing that actually kills, so a point near one is
    // no place to arrive, whoever left it there and whether or not anyone is
    // still standing in it. A spectating client is SOLID_NOT and invisible to
    // the program's own test, so arrivals were handed the point it spawned on
    // and died to the teledeath it left there.
    for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 NameWord=0;
        if (!Host.ReadEntityField(Entity,Class.Offset,1,&NameWord,Error)) return false;
        if (NameWord>MAX_int32) continue;
        if (Server->GetRuntime().GetString(static_cast<int32>(NameWord))!=TEXT("teledeath")) continue;
        FVector Position;
        if (!Vector(Entity,Origin,Position)) return false;
        Hazards.Add(Position);
    }
    // The program may hand out any point it reads as empty, and which one it
    // picks depends on its own scan order, so a join is safe only when every
    // point it could offer is clear. A point it would refuse cannot be offered
    // and does not have to be clear: on a map where a player stands on one all
    // match, as an idle human does, nothing would ever be safe otherwise.
    int32 Offered=0;
    for (const FVector& Spot : SpawnSpots)
    {
        const FVector Probe=Spot+FVector(0,0,OfferedProbeHeight);
        bool bHolds=false;
        for (const FVector& Centre : Centres)
            if (FVector::Distance(Probe,Centre)<=OfferedProbeRadius) { bHolds=true; break; }
        if (bHolds) continue;
        ++Offered;
        for (const FVector& Hazard : Hazards)
            if (FVector::Distance(Spot,Hazard)<TeledeathClearance) { bSafe=false; return true; }
    }
    bSafe=Offered>0;
    return true;
}

bool FQuakeBotRoster::JoinNextClient(FString& Error)
{
    const int32 Index=JoinedClients;
    if (!Clients.IsValidIndex(Index)) { Error=TEXT("No native bot is waiting to join"); return false; }
    const int32 Entity=Index+2;
    if (!SlotCharacters.IsValidIndex(Index)) { Error=TEXT("A native bot has no character"); return false; }
    const int32 Character=SlotCharacters[Index];
    if (!Game.AddScriptedClient(Entity,NameFor(Character),FQuakeBotCharacters::ColorsFor(Character),Error)) return false;
    ++JoinedClients; JoinWaitSince=-1.f;
    if (!Game.SetLocalBotTransitions(true,JoinedClients,Error))
    {
        const FString Detail=Error; FString Cleanup; --JoinedClients;
        if (!Game.RemoveScriptedClient(Entity,Cleanup))
        {
            Game.Shutdown();
            Error=Cleanup.IsEmpty() ? Detail : Detail+TEXT("; ")+Cleanup;
        }
        else Error=Detail;
        return false;
    }
    StartDemo(Entity,NameFor(Character));
    JoinCareer(Index);
    return true;
}

bool FQuakeBotRoster::ResolveCharacter(int32 Index,FString& Error)
{
    if (SlotCharacters.IsValidIndex(Index)) return true;
    // Slots are resolved in order, so the list never has a gap.
    const int32 Character=Index==SlotCharacters.Num() ? FQuakeBotCharacters::Instance().CharacterFor(Index) : INDEX_NONE;
    if (Character==INDEX_NONE)
    { Error=FString::Printf(TEXT("The bot character pool has no character for bot %d"),Index+1); return false; }
    SlotCharacters.Add(Character);
    return true;
}

bool FQuakeBotRoster::GetRecord(int32 Index,int32& Kills,int32& Deaths,float& Seconds) const
{
    if (!RecordKills.IsValidIndex(Index)) return false;
    Kills=RecordKills[Index]; Deaths=RecordDeaths[Index]; Seconds=RecordTime[Index];
    return true;
}

void FQuakeBotRoster::JoinCareer(int32 Index)
{
    FQuakeBotCharacters& Characters=FQuakeBotCharacters::Instance();
    Characters.Joined(SlotCharacters[Index],MemoryIdentity.MapName);
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (CareerFrags.Num()<=Index)
    {
        CareerFrags.SetNumZeroed(Index+1); CareerAlive.SetNumZeroed(Index+1);
        PeriodFrags.SetNumZeroed(Index+1); PeriodDeaths.SetNumZeroed(Index+1); PeriodTime.SetNumZeroed(Index+1);
    }
    if (RecordKills.Num()<=Index) { RecordKills.SetNumZeroed(Index+1); RecordDeaths.SetNumZeroed(Index+1); RecordTime.SetNumZeroed(Index+1); }
    PeriodFrags[Index]=PeriodDeaths[Index]=0; PeriodTime[Index]=0.f;
    RecordKills[Index]=RecordDeaths[Index]=0; RecordTime[Index]=0.f;
    CareerFrags[Index]=Server ? FieldOf(*Server,Index+2,TEXT("frags")) : 0.f;
    CareerAlive[Index]=Server && FieldOf(*Server,Index+2,TEXT("health"))>0.f;
}

void FQuakeBotRoster::UpdateCareers()
{
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Server) return;
    FQuakeBotCharacters& Characters=FQuakeBotCharacters::Instance();
    const float Now=Server->GetTime();
    const float Elapsed=CareerTime>=0.f && Now>CareerTime ? Now-CareerTime : 0.f;
    CareerTime=Now;
    const FString& MapName=MemoryIdentity.MapName;
    const int32 InPlay=FMath::Min3(JoinedClients,CareerFrags.Num(),FMath::Min(SlotCharacters.Num(),RecordKills.Num()));
    for (int32 Index=0; Index<InPlay; ++Index)
    {
        const int32 Character=SlotCharacters[Index], Entity=Index+2;
        Characters.Played(Character,MapName,Elapsed);
        PeriodTime[Index]+=Elapsed; RecordTime[Index]+=Elapsed;
        // QuakeC adds a frag for a kill and takes one for a suicide or a death
        // with no killer; the obituaries below say who and with what. A kill
        // is a frag gained, so a suicide costs its death once, not twice.
        const float Frags=FieldOf(*Server,Entity,TEXT("frags"));
        const int32 Change=FMath::RoundToInt(Frags-CareerFrags[Index]);
        if (Change>0) { Characters.Fragged(Character,MapName,Change); PeriodFrags[Index]+=Change; RecordKills[Index]+=Change; }
        for (int32 Penalty=0; Penalty<-Change && Penalty<8; ++Penalty) Characters.Penalized(Character);
        CareerFrags[Index]=Frags;
        const bool bAlive=FieldOf(*Server,Entity,TEXT("health"))>0.f;
        if (CareerAlive[Index] && !bAlive) { Characters.Died(Character,MapName); ++PeriodDeaths[Index]; ++RecordDeaths[Index]; }
        CareerAlive[Index]=bAlive;
    }
    TArray<FString> Lines;
    Map->GetBroadcastLines(BroadcastCursor,Lines);
    for (const FString& Line : Lines) Characters.Obituary(Line,MakeArrayView(SlotCharacters).Left(InPlay));
    if (PeriodStart<0.f || Now<PeriodStart) PeriodStart=Now;
    if (Now-PeriodStart>=FQuakeBotCharacters::PeriodSeconds) EndPeriod(Now);
    if (Now>=NextProfileSave) { Characters.Save(); NextProfileSave=Now+60.f; }
}

void FQuakeBotRoster::EndPeriod(float Now)
{
    // Each bot's result is its frags less its deaths a minute, against the
    // average of every bot that played most of the period: a strong lobby
    // doesn't count against it, nor a weak one for it.
    FQuakeBotCharacters& Characters=FQuakeBotCharacters::Instance();
    PeriodStart=Now;
    TArray<int32,TInlineAllocator<16>> Played; TArray<float,TInlineAllocator<16>> Rates;
    for (int32 Index=0; Index<JoinedClients && Index<PeriodTime.Num() && Index<SlotCharacters.Num(); ++Index)
        if (PeriodTime[Index]>=FQuakeBotCharacters::PeriodSeconds*.5f)
        { Played.Add(Index); Rates.Add((PeriodFrags[Index]-PeriodDeaths[Index])*60.f/PeriodTime[Index]); }
    if (Characters.CanEvolve() && Played.Num()>=2)
    {
        float Mean=0.f; for (const float Rate : Rates) Mean+=Rate; Mean/=Rates.Num();
        for (int32 I=0; I<Played.Num(); ++I)
        {
            const int32 Index=Played[I];
            const int32 Character=SlotCharacters[Index];
            Characters.EndPeriod(Character,Rates[I]-Mean);
            if (Clients.IsValidIndex(Index)) Clients[Index]->SetStyle(StyleFor(Character,Index+2));
        }
    }
    for (int32 Index=0; Index<PeriodTime.Num(); ++Index) { PeriodFrags[Index]=PeriodDeaths[Index]=0; PeriodTime[Index]=0.f; }
}

void FQuakeBotRoster::StartDemo(int32 Entity,const FString& Name)
{
    FString Directory; float Interval=0.f;
    FQuakeCMapWorld* Map=Game.GetMap();
    if (!Map || !BotDemoSettings(Directory,Interval)) return;
    static int32 Serial=0;
    const FString Path=Directory/FString::Printf(TEXT("%s-%s-%03d-%02d-%s.dem"),*MemoryIdentity.MapName.Replace(TEXT(":"),TEXT("@")),
        *FDateTime::Now().ToString(TEXT("%Y%m%d%H%M%S")),++Serial,Entity,*DemoFileName(Name));
    FString Error;
    // A demo is a diagnostic: one that cannot start leaves the match alone.
    if (Map->StartDemo(Entity,Path,Interval,Error)) { UE_LOG(LogTemp,Display,TEXT("Recording bot %d to %s"),Entity,*Path); }
    else { UE_LOG(LogTemp,Warning,TEXT("Cannot record bot %d: %s"),Entity,*Error); }
}

void FQuakeBotRoster::StopDemo(int32 Entity)
{
    FString Error;
    if (FQuakeCMapWorld* Map=Game.GetMap(); Map && !Map->StopDemo(Entity,Error))
    { UE_LOG(LogTemp,Warning,TEXT("Bot %d's demo did not close cleanly: %s"),Entity,*Error); }
}

bool FQuakeBotRoster::JoinWaitingClients(FString& Error)
{
    // With nobody waiting there is no wait to time, and a stale start would let
    // a later arrival skip its own patience.
    if (JoinedClients>=Clients.Num()) { JoinWaitSince=-1.f; return true; }
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Server) { Error=TEXT("Native bot roster lost its game world"); return false; }
    bool bSafe=false;
    if (!IsJoinSafe(bSafe,Error)) return false;
    // Each arrival stands on the point it took, so the next bot sees one fewer.
    // Several can still join in the same frame while points remain free, which
    // is how a small roster on a roomy map fills at once, as it did before.
    while (bSafe && JoinedClients<Clients.Num())
        if (!JoinNextClient(Error) || !IsJoinSafe(bSafe,Error)) return false;
    if (bSafe || JoinedClients>=Clients.Num()) return true;
    const float Now=Server->GetTime();
    if (JoinWaitSince<0.f || Now<JoinWaitSince) { JoinWaitSince=Now; return true; }
    if (Now-JoinWaitSince<SpawnWaitPatience) return true;
    UE_LOG(LogTemp,Display,TEXT("Native bot roster: every deathmatch spawn point stayed occupied for %.0f seconds, so bot %d joins and may telefrag"),
        SpawnWaitPatience,JoinedClients+2);
    return JoinNextClient(Error);
}

bool FQuakeBotRoster::StartClients(int32 Count,TConstArrayView<float> Skills,FString& Error)
{
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Game.IsActive() || !Map || !Server || !Map->GetTrace() || !Clients.IsEmpty())
    { Error=TEXT("Native bot roster lost its game world"); return false; }
    if (!Teleports.Build(Graph,*Server,Error)) return false;
    // Every lift link must match a unique live plat; generated links also
    // carry their own captured entity and safety metadata.
    if (!Platforms.Build(Graph,*Server,Error)) return false;
    SharedNavigation.Reset(Graph,MemorySettings.bLearning);
    BaseNodeCount=Graph.GetNodes().Num();
    if (BeginMemory())
    {
        // The bots join from Think when the saved routes have been walked.
        GenerationState=EGenerationState::Remembering; GenerationCount=Count;
        GenerationSkills.Reset(); for (float Skill : Skills) GenerationSkills.Add(Skill);
        return true;
    }
    return FinishClients(Count,Skills,Error);
}

bool FQuakeBotRoster::FinishClients(int32 Count,TConstArrayView<float> Skills,FString& Error)
{
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Game.IsActive() || !Map || !Server || !Map->GetTrace() || !Clients.IsEmpty())
    { Error=TEXT("Native bot roster lost its game world"); return false; }
    if (AutoTrainingCoverage)
    {
        const auto& Walks=SharedNavigation.GetScoutedWalks(Graph);
        AutoTrainingCoverage->ImportedWalks.Init(false,Walks.Num());
        for (int32 I=0; I<Walks.Num(); ++I) AutoTrainingCoverage->ImportedWalks[I]=Walks[I].Traversals>0;
    }
    JoinedClients=0; JoinWaitSince=-1.f;
    auto Fail=[&]() {
        const FString Detail=Error; FString Cleanup;
        if (!Stop(Cleanup) && !Cleanup.IsEmpty()) Error=Detail+TEXT("; ")+Cleanup;
        else Error=Detail;
        return false;
    };
    // Ownership is claimed before the first join so that a join can keep the
    // transition count in step with the clients that actually exist.
    if (!Game.SetLocalBotTransitions(true,0,Error)) return Fail();
    bOwnsTransitions=true;
    if (!CaptureSpawnSpots(Error)) return Fail();
    for (int32 I=0; I<Count; ++I) if (!ResolveCharacter(I,Error)) return Fail();
    for (int32 I=0; I<Count; ++I)
    {
        Clients.Add(MakeUnique<FQuakeBotBrain>(Game,I+2,Graph,Fit,&Teleports,Skills.IsValidIndex(I) ? Skills[I] : -1.f,&Platforms,&SharedNavigation));
        Clients.Last()->SetTacticalMap(MemoryIdentity.MapName);
        Clients.Last()->SetStyle(StyleFor(SlotCharacters[I],I+2));
    }
    // Whoever cannot have a free point yet arrives from Think instead.
    if (!JoinWaitingClients(Error)) return Fail();
    if (MemorySettings.bLearning) StartScout();
    return true;
}
bool FQuakeBotRoster::Think(FString& Error)
{
    if (GenerationState==EGenerationState::Remembering)
    {
        Error.Reset(); FQuakeCMapWorld* Map=Game.GetMap();
        if (!Game.IsActive() || !Map || !Map->GetOwnershipServer() || !Map->GetTrace()) { Error=TEXT("Saved bot navigation lost its game world"); return false; }
        if (!MemoryTask.IsValid()) { Error=TEXT("Saved bot navigation check is unavailable"); return false; }
        if (!MemoryTask.IsCompleted()) return true;
        FRemembered Remembered=MoveTemp(MemoryTask.GetResult());
        MemoryTask={};
        const int32 Count=GenerationCount; TArray<float> Skills=MoveTemp(GenerationSkills);
        GenerationState=EGenerationState::None; GenerationCount=0;
        TakeMemory(MoveTemp(Remembered));
        if (!FinishClients(Count,Skills,Error)) return false;
        AnnounceGenerated();
    }
    else if (IsGenerating())
    {
        Error.Reset(); FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
        if (!Game.IsActive() || !Map || !Server || !Map->GetTrace()) { Error=TEXT("Generated navigation lost its game world"); return false; }
        if (GenerationState==EGenerationState::Waiting)
        {
            if (Server->GetTime()<GenerationCaptureTime) return true;
            FQuakeBotGeneratedNav::FInputs Inputs;
            if (!FQuakeBotGeneratedNav::CaptureInputs(*Server,Inputs,Error)) return false;
            TArray<FQuakeBotGeneratedNav::FPlatform> CapturedPlatforms;
            if (!FQuakeBotGeneratedNav::CapturePlatforms(*Server,*Map->GetTrace(),CapturedPlatforms,Error)) return false;
            TArray<FQuakeCHullTrace::FCapturedMapBrush> CapturedSupports;
            if (!FQuakeBotGeneratedNav::CaptureSupports(*Server,*Map->GetTrace(),CapturedSupports,Error)) return false;
            const int32 LandingSeeds=FQuakeBotGeneratedNav::AddPlatformSeeds(CapturedPlatforms,Inputs);
            UE_LOG(LogTemp,Display,TEXT("Generated navigation: %d platform landing seeds from %d platforms"),LandingSeeds,CapturedPlatforms.Num());
            auto Snapshot=Map->GetTrace()->CaptureStaticSnapshot(Error); if (!Snapshot) return false;
            GenerationCancel=MakeShared<FQuakeBotGeneratedNav::FCancel,ESPMode::ThreadSafe>();
            GenerationTask=FQuakeBotGeneratedNav::Begin(
                MoveTemp(Snapshot),MoveTemp(Inputs.Seeds),MoveTemp(Inputs.ExclusionBounds),4096,GenerationCancel.ToSharedRef(),
                MoveTemp(Inputs.Teleports),MoveTemp(Inputs.TeleportDestinations),MoveTemp(CapturedPlatforms),MoveTemp(CapturedSupports),MoveTemp(Inputs.Pads));
            GenerationState=EGenerationState::Running; return true;
        }
        if (!GenerationTask.IsValid()) { Error=TEXT("Generated navigation worker is unavailable"); return false; }
        if (!GenerationTask.IsCompleted()) return true;
        auto Result=MoveTemp(GenerationTask.GetResult());
        GenerationTask={};
        GenerationCancel.Reset();
        if (!Graph.LoadGenerated(Result,Error,&Fit)) return false;
        UE_LOG(LogTemp,Display,TEXT("Generated bot navigation for %s: %d ways out of water"),*GenerationMap,Result.Stats.WaterExits);
        const FString MapName=GenerationMap; const int32 Count=GenerationCount; TArray<float> Skills=MoveTemp(GenerationSkills);
        GenerationState=EGenerationState::None; GenerationMap.Reset(); GenerationCount=0;
        if (!StartClients(Count,Skills,Error)) return false;
        // Told when the bots start: the routes they remember count among its nodes.
        GeneratedNotice=TPair<FString,bool>(MapName,Result.bLimited);
        if (GenerationState!=EGenerationState::Remembering) AnnounceGenerated();
    }
    if (!Game.IsActive()) { Error=TEXT("Native bot roster is not active"); return false; }
    if (Clients.IsEmpty()) return true;
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map->GetOwnershipServer();
    const float Time=Server->GetTime();
    if (AutoTrainingCoverage && !AutoTrainingCoverage->Stats.bKnown)
    {
        if (Time<AutoTrainingCoverage->CaptureTime) return true;
        CaptureAutoTrainingCoverage(*Server,*Map->GetTrace());
    }
    else if (AutoTrainingCoverage && Time>=AutoTrainingCoverage->NextSample)
    {
        ObserveAutoTrainingCoverage(*Server,*Map->GetTrace());
        AutoTrainingCoverage->NextSample=Time+.1f;
    }
    if (!JoinWaitingClients(Error)) return false;
    UpdateCareers();
    if (ScoutTask.IsValid() && ScoutTask.IsCompleted())
    {
        auto Result=MoveTemp(ScoutTask.GetResult());
        ScoutTask={};
        ScoutCancel.Reset();
        AcceptScout(MoveTemp(Result));
    }
    if (!Graph.RefreshReachability(*Game.GetMap()->GetOwnershipServer(),Fit,Error,&Teleports,&Platforms)) return false;
    SharedNavigation.BeginFrame();
    // A bot still waiting for a spawn point has no client to drive.
    if (JoinedClients>0)
    {
        const int32 Turn=PlanningTurn%JoinedClients;
        for (int32 I=0; I<JoinedClients; ++I) if (!Clients[I]->Think(Error,I==Turn)) return false;
        PlanningTurn=(Turn+1)%JoinedClients;
    }
    if (MemorySettings.bLearning && !ScoutTask.IsValid() && Time>=NextScoutTime)
    {
        FVector Focus;
        // A saturated focus must not repeatedly starve requests elsewhere.
        for (int32 I=0; I<4 && !ScoutTask.IsValid() && SharedNavigation.TakeScoutRequest(Time,Focus); ++I) StartScout(Focus);
        if (AutoTrainingCoverage && !ScoutTask.IsValid()) ScoutAutoTrainingCoverage(Time);
        if (!ScoutTask.IsValid() && !bSurveyExhausted) StartScout();
        NextScoutTime=Time+2.f;
    }
    if (Time>=NextSaveTime) { SaveMemory(); NextSaveTime=Time+30.f; }
    return true;
}

TArray<float> FQuakeBotRoster::GetSkills() const
{
    TArray<float> Skills;
    if (IsGenerating())
    {
        Skills=GenerationSkills;
        while (Skills.Num()<GenerationCount) Skills.Add(-1.f);
    }
    else for (const TUniquePtr<FQuakeBotBrain>& Client : Clients) Skills.Add(Client->GetSkillOverride());
    return Skills;
}

bool FQuakeBotRoster::Add(FString& Error)
{
    Error.Reset();
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    const int32 Index=Clients.Num(), Entity=Index+2;
    if (!Game.IsActive() || !Map || !Server || !Map->GetTrace() || IsGenerating() || !bOwnsTransitions)
    { Error=TEXT("Native bot roster is not ready"); return false; }
    if (Index>=FQuakeLimits::MaxBots || Entity>Server->GetMaxClients())
    { Error=TEXT("No native bot slots are available"); return false; }
    if (!ResolveCharacter(Index,Error)) return false;
    Clients.Add(MakeUnique<FQuakeBotBrain>(Game,Entity,Graph,Fit,&Teleports,-1.f,&Platforms,&SharedNavigation));
    Clients.Last()->SetTacticalMap(MemoryIdentity.MapName);
    Clients.Last()->SetStyle(StyleFor(SlotCharacters[Index],Entity));
    // The bot belongs to the roster at once and takes a spawn point as soon as
    // one is free, which is usually this same frame.
    if (!JoinWaitingClients(Error)) { Clients.Pop(); return false; }
    return true;
}

bool FQuakeBotRoster::RemoveLast(FString& Error)
{
    Error.Reset();
    if (!Game.IsActive() || IsGenerating() || !bOwnsTransitions)
    { Error=TEXT("Native bot roster is not ready"); return false; }
    if (Clients.IsEmpty()) { Error=TEXT("There are no native bots to remove"); return false; }
    // A bot still waiting for a spawn point has no client in the world yet, so
    // nothing but the roster entry has to go.
    if (Clients.Num()>JoinedClients)
    {
        Clients.Pop();
        if (Clients.Num()<=JoinedClients) JoinWaitSince=-1.f;
        return true;
    }
    const int32 Entity=Clients.Num()+1;
    StopDemo(Entity);
    if (!Game.RemoveScriptedClient(Entity,Error)) return false;
    Clients.Pop(); --JoinedClients;
    if (!Game.SetLocalBotTransitions(true,JoinedClients,Error))
    {
        // Removal already changed the world. Do not leave a live match whose
        // transition state no longer agrees with its roster.
        Game.Shutdown();
        return false;
    }
    PlanningTurn=JoinedClients>0 ? PlanningTurn%JoinedClients : 0;
    return true;
}

void FQuakeBotRoster::CancelNavigationTasks()
{
    // Tasks own their static inputs. Discard the results here and let workers
    // observe cancellation without waiting during travel or shutdown.
    if (GenerationCancel) GenerationCancel->Cancel();
    if (ScoutCancel) ScoutCancel->Cancel();
    ScoutTask={};
    ScoutCancel.Reset();
    GenerationTask={};
    GenerationCancel.Reset();
    MemoryTask={};
    GeneratedNotice.Reset();
    GenerationState=EGenerationState::None;
    GenerationMap.Reset(); GenerationCount=0; GenerationSkills.Reset();
}

bool FQuakeBotRoster::Stop(FString& Error)
{
    CancelNavigationTasks();
    Error.Reset();
    SaveMemory(); bMemoryReady=false;
    if (AutoTrainingCoverage) DisableAutoTrainingCoverage();
    UpdateCareers(); FQuakeBotCharacters::Instance().Save();
    CareerFrags.Reset(); CareerAlive.Reset(); CareerTime=-1.f; NextProfileSave=0.f;
    PeriodFrags.Reset(); PeriodDeaths.Reset(); PeriodTime.Reset(); PeriodStart=-1.f;
    const int32 Count=JoinedClients; Clients.Empty(); PlanningTurn=0; SharedNavigation.BeginFrame();
    JoinedClients=0; JoinWaitSince=-1.f; SpawnSpots.Reset();
    for (int32 Entity=Count+1; Entity>=2; --Entity) StopDemo(Entity);
    if (!Game.IsActive()) { bOwnsTransitions=false; return true; }
    if (bOwnsTransitions && !Game.SetLocalBotTransitions(false,Count,Error)) return false;
    bOwnsTransitions=false;
    for (int32 Entity=Count+1; Entity>=2; --Entity)
        if (!Game.RemoveScriptedClient(Entity,Error)) return false;
    return true;
}

FString FQuakeBotRoster::MovementHash() const
{
    // Bump this model tag when movement prediction, route following or hull
    // conventions change. Cvar changes during a match suppress its disk flush.
    FString Text=TEXT("bot-walk-memory-v1;hull=-16,-16,-24:16,16,32;step=18;hz=72;");
    const FQuakeCMapWorld* Map=Game.GetMap();
    for (const TCHAR* Name : {TEXT("sv_maxspeed"),TEXT("sv_friction"),TEXT("edgefriction"),TEXT("sv_stopspeed"),
        TEXT("sv_accelerate"),TEXT("sv_gravity"),TEXT("sv_maxvelocity"),TEXT("sv_nostep")})
    {
        float Value=0; FString Error;
        if (!Map || !Map->GetCvar(Name,Value,Error) || !FMath::IsFinite(Value)) return FString();
        Text+=FString::Printf(TEXT("%s=%.9g;"),Name,Value);
    }
    if (FQuakeCUserMove::GetGame()) Text+=FString::Printf(TEXT("player=%d;"),FQuakeCUserMove::GetGame());
    TArray<uint8> Program;
    if (!FQuakePak::ReadEntry(FQuakePak::GetDataDirectory(),TEXT("progs.dat"),Program)) return FString();
    Text+=FQuakeBotNavMemory::HashBytes(Program);
    FTCHARToUTF8 Utf8(*Text);
    return FQuakeBotNavMemory::HashBytes(MakeArrayView(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length()));
}

void FQuakeBotRoster::CaptureAutoTrainingCoverage(FQuakeCServer& Server,const FQuakeCHullTrace& Trace)
{
    auto& Coverage=*AutoTrainingCoverage;
    auto& Goals=Coverage.Goals;
    const auto& Nodes=Graph.GetNodes();

    // A fixed set of checkpoints keeps generated additions from changing the
    // denominator. A finer vertical stride distinguishes stacked passages.
    TSet<FIntVector> Cells;
    constexpr double CellWidth=256.0,CellHeight=128.0;
    for (int32 Node=0; Node<BaseNodeCount; ++Node)
    {
        if (!Fit.NodeClear.IsValidIndex(Node) || !Fit.NodeClear[Node]) continue;
        const FVector Floor=Nodes[Node].Origin;
        const FIntVector Cell(FMath::FloorToInt(Floor.X/CellWidth),FMath::FloorToInt(Floor.Y/CellWidth),FMath::FloorToInt(Floor.Z/CellHeight));
        if (Cells.Contains(Cell)) continue;
        Cells.Add(Cell);
        Goals.Add({Floor,Node});
    }

    // Survey map pickups once after their delayed spawn thinks. A temporarily
    // hidden item still has its normal touch method and remains a location.
    const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    const FQuakeCMapWorld* Map=Game.GetMap();
    FQuakeCDefinition Origin,Touch;
    if (Program.FindField(TEXT("origin"),Origin) && Program.FindField(TEXT("touch"),Touch))
    {
        const auto& Sources=Map->GetSpawnSourceProperties();
        FString Error;
        for (const auto& Record : Map->GetRecords())
        {
            if (Record.Result!=EQuakeCMapSpawnResult::Spawned || !Sources.IsValidIndex(Record.SourceIndex)) continue;
            const FString* Class=Sources[Record.SourceIndex].Find(TEXT("classname"));
            if (!Class || (!Class->StartsWith(TEXT("item_")) && !Class->StartsWith(TEXT("weapon_")))) continue;
            const int32 Entity=Record.Entity;
            uint32 Callback=0,Words[3]; float Components[3];
            if (!Host.IsAlive(Entity) || Host.GetEntityGeneration(Entity)!=Record.Generation ||
                !Host.ReadEntityField(Entity,Touch.Offset,1,&Callback,Error) || Callback==0 ||
                !Host.ReadEntityField(Entity,Origin.Offset,3,Words,Error)) continue;
            FMemory::Memcpy(Components,Words,sizeof(Components));
            const FVector Position(Components[0],Components[1],Components[2]);
            if (Position.ContainsNaN() || Position.GetAbsMax()>1000000.0) continue;
            Goals.Add({Position,INDEX_NONE,Record.SourceIndex});
        }
    }

    auto& Stats=Coverage.Stats;
    Stats.BspHash=Trace.GetBspHash();
    TArray<uint8> Bytes;
    FMemoryWriter Writer(Bytes);
    FString Version=TEXT("bot-auto-coverage-v2"),GraphHash=MemoryIdentity.GraphHash,Movement=MemoryIdentity.MovementHash;
    Writer<<Version<<Stats.BspHash<<GraphHash<<Movement;
    // Base graph order and authored entity order survive a reload. The live
    // pickup may settle at a slightly different height on a moving brush.
    for (auto& Goal : Goals) Writer<<Goal.Node<<Goal.PickupSource;
    Stats.Revision=FQuakeBotNavMemory::HashBytes(Bytes);
    Stats.Goals=Goals.Num();
    Stats.bKnown=true;

    Coverage.Visited.Init(false,Goals.Num());
    const auto& Previous=Coverage.Previous;
    if (Previous.bKnown && Previous.Revision==Stats.Revision && Previous.Goals==Stats.Goals)
        for (const int32 Index : Previous.VerifiedGoals)
            if (Coverage.Visited.IsValidIndex(Index)) Coverage.Visited[Index]=true;
    SharedNavigation.SetAutoTrainingGoals(BaseNodeCount);
    for (int32 I=0; I<Goals.Num(); ++I)
        if (!Coverage.Visited[I]) SharedNavigation.SetAutoTrainingGoal(Goals[I].Node,true);

    // Previously saved, revalidated routes establish visits near their
    // actual endpoints even on the first run with a coverage report.
    const auto& Walks=SharedNavigation.GetScoutedWalks(Graph);
    TBitArray<> ImportedEndpoints(false,Nodes.Num());
    for (TConstSetBitIterator<> It(Coverage.ImportedWalks); It; ++It)
    {
        const auto& Walk=Walks[It.GetIndex()];
        ImportedEndpoints[Walk.From]=true;
        ImportedEndpoints[Walk.To]=true;
    }
    for (TConstSetBitIterator<> It(ImportedEndpoints); It; ++It)
        VisitAutoTrainingGoals(Nodes[It.GetIndex()].Origin+FVector(0,0,24),Trace,0);
    Coverage.NextFocus=Server.GetTime()+8.f;
}

void FQuakeBotRoster::ObserveAutoTrainingCoverage(FQuakeCServer& Server,const FQuakeCHullTrace& Trace)
{
    auto& Coverage=*AutoTrainingCoverage;
    if (Coverage.Visited.Find(false)==INDEX_NONE) return;
    const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    FQuakeCDefinition Origin,Health,Deferred;
    if (!Program.FindField(TEXT("origin"),Origin) || !Program.FindField(TEXT("health"),Health)) return;
    const bool bHasDeferred=Program.FindField(TEXT("spawn_deferred"),Deferred);
    FString Error;
    for (int32 Entity=2; Entity<=JoinedClients+1; ++Entity)
    {
        uint32 HealthWord=0,DeferredWord=0,Words[3]; float HealthValue=0.f,Components[3];
        if (!Host.IsAlive(Entity) || !Host.ReadEntityField(Entity,Health.Offset,1,&HealthWord,Error) ||
            (bHasDeferred && (!Host.ReadEntityField(Entity,Deferred.Offset,1,&DeferredWord,Error) || DeferredWord!=0)) ||
            !Host.ReadEntityField(Entity,Origin.Offset,3,Words,Error)) continue;
        FMemory::Memcpy(&HealthValue,&HealthWord,sizeof(HealthValue));
        FMemory::Memcpy(Components,Words,sizeof(Components));
        const FVector Position(Components[0],Components[1],Components[2]);
        if (!FMath::IsFinite(HealthValue) || HealthValue<=0.f || Position.ContainsNaN())
        { Coverage.LastPosition.Remove(Entity); continue; }
        const FVector* Previous=Coverage.LastPosition.Find(Entity);
        const bool bMoved=Previous && !Previous->Equals(Position,.1);
        Coverage.LastPosition.Add(Entity,Position);
        if (bMoved) VisitAutoTrainingGoals(Position,Trace,Entity);
    }
}

void FQuakeBotRoster::VisitAutoTrainingGoals(const FVector& Position,const FQuakeCHullTrace& Trace,int32 IgnoredEntity)
{
    auto& Coverage=*AutoTrainingCoverage;
    FString Error;
    for (int32 I=0; I<Coverage.Goals.Num(); ++I)
    {
        if (Coverage.Visited[I]) continue;
        const auto& Goal=Coverage.Goals[I];
        const bool bPickup=Goal.PickupSource!=INDEX_NONE;
        const FVector Center=Goal.Floor+FVector(0,0,bPickup ? 8.0 : 24.0);
        if (FMath::Abs(Position.Z-Center.Z)>32.0 || FVector::DistSquared2D(Position,Center)>FMath::Square(bPickup ? 32.0 : 48.0)) continue;
        FQuakeCTraceResult Hit;
        if (!Trace.TraceLine(Position,Center,1,IgnoredEntity,Hit,Error) || Hit.bStartSolid || Hit.Fraction<1.f) continue;
        Coverage.Visited[I]=true;
        SharedNavigation.SetAutoTrainingGoal(Goal.Node,false);
    }
}

void FQuakeBotRoster::ScoutAutoTrainingCoverage(float Time)
{
    auto& Coverage=*AutoTrainingCoverage;
    if (Time<Coverage.NextFocus || Coverage.Goals.IsEmpty()) return;
    Coverage.NextFocus=Time+8.f;
    int32 Attempts=0;
    for (int32 I=0; I<Coverage.Goals.Num() && Attempts<4 && !ScoutTask.IsValid(); ++I)
    {
        const int32 Index=Coverage.FocusCursor;
        Coverage.FocusCursor=(Coverage.FocusCursor+1)%Coverage.Goals.Num();
        if (Coverage.Visited[Index]) continue;
        ++Attempts;
        StartScout(Coverage.Goals[Index].Floor);
    }
}

void FQuakeBotRoster::AnnounceGenerated()
{
    if (!GeneratedNotice) return;
    const FString MapName=GeneratedNotice->Key; const bool bLimited=GeneratedNotice->Value;
    GeneratedNotice.Reset();
    FQuakeClient::Get().Print(FString::Printf(TEXT("Generated bot navigation: %d nodes%s.\n"),Graph.GetNodes().Num(),bLimited ? TEXT(" (limited)") : TEXT("")));
    UE_LOG(LogTemp,Display,TEXT("Generated bot navigation for %s: %d nodes, %d links, limited %d"),*MapName,Graph.GetNodes().Num(),Graph.GetLinks().Num(),bLimited);
}

bool FQuakeBotRoster::BeginMemory()
{
    MemoryStatus=TEXT("off");
    if (!MemorySettings.CanLoad() && !AutoTrainingCoverage) return false;
    auto* Trace=Game.GetMap()->GetTrace();
    MemoryIdentity.BspHash=Trace->GetBspHash();
    TArray<uint8> Bytes; FMemoryWriter Writer(Bytes);
    int32 Version=Graph.GetVersion(); Writer<<Version;
    int32 NodeCount=Graph.GetNodes().Num(),LinkCount=Graph.GetLinks().Num(),TraversalCount=Graph.GetTraversals().Num();
    bool bGenerated=Fit.bGenerated; Writer<<NodeCount<<LinkCount<<TraversalCount<<bGenerated;
    for (auto Node : Graph.GetNodes())
        Writer<<Node.Origin<<Node.Flags<<Node.Radius<<Node.FirstLink<<Node.LinkCount;
    for (auto Link : Graph.GetLinks()) Writer<<Link.Target<<Link.Type<<Link.Traversal;
    for (auto Traversal : Graph.GetTraversals()) for (FVector& Point : Traversal.Points) Writer<<Point;
    MemoryIdentity.GraphHash=FQuakeBotNavMemory::HashBytes(Bytes);
    MemoryIdentity.MovementHash=MovementHash();
    if (!MemorySettings.CanLoad()) return false;
    if (MemoryIdentity.MovementHash.IsEmpty()) { MemoryStatus=TEXT("identity unavailable"); return false; }
    TArray<FQuakeBotNavMemory::FEntry> Entries; FString Error;
    const auto Result=FQuakeBotNavMemory::Load(MemoryIdentity,Entries,Error,MemoryDirectory);
    if (Result!=FQuakeBotNavMemory::ELoadResult::Loaded)
    {
        bMemoryReady=true;
        MemoryStatus=Result==FQuakeBotNavMemory::ELoadResult::Missing ? TEXT("no saved routes") :
            Result==FQuakeBotNavMemory::ELoadResult::Stale ? TEXT("stale cache ignored") : TEXT("cache rejected");
        UE_LOG(LogTemp,Display,TEXT("Bot memory %s: %s %s"),*MemoryIdentity.MapName,*MemoryStatus,*Error);
        return false;
    }
    // Each route is walked from rest, and back again, as the frame would walk
    // it: these walks meet the map's fixed geometry only (no entity), so the
    // snapshot's are the same walks. Which returns are needed depends on the
    // routes taken before, so every return is walked here and TakeMemory uses
    // the ones it needs. Saving waits for TakeMemory, or a roster stopped
    // first would save over the routes it never took back.
    MemoryStatus=TEXT("checking saved routes");
    MemoryTask=UE::Tasks::Launch(TEXT("QuakeBotMemoryCheck"),[World=Trace->CaptureStaticSnapshot(Error),Entries=MoveTemp(Entries)]() mutable {
        FRemembered Out; Out.Checks.SetNum(Entries.Num()); FString WalkError;
        auto Walk=[&](const FVector& From,const FVector& To,EQuakeBotNavTraversal Kind,FBox& Bounds) {
            bool bArrived=false,bWater=false;
            if (!World) return false;
            if (Kind==EQuakeBotNavTraversal::Swim)
                return FQuakeBotWalkProbe::SimulateSwim(*World,From+FVector(0,0,24),To+FVector(0,0,24),
                    bArrived,bWater,Bounds,WalkError) && bArrived && bWater && Bounds.IsValid;
            return FQuakeBotWalkProbe::SimulateSettled(*World,From+FVector(0,0,24),To+FVector(0,0,24),
                bArrived,WalkError,&bWater,&Bounds) && bArrived && !bWater && Bounds.IsValid;
        };
        for (int32 I=0; I<Entries.Num(); ++I)
        {
            const auto& Entry=Entries[I]; auto& Check=Out.Checks[I];
            if (!(Check.bWalks=Walk(Entry.From,Entry.To,Entry.Kind,Check.Bounds))) continue;
            Check.ReturnKind=Entry.Kind;
            if ((Check.bReturns=Walk(Entry.To,Entry.From,Check.ReturnKind,Check.ReturnBounds))) continue;
            // A crossing can walk in one direction and swim in the other.
            // Reconstruct the return even if only its dry half was saved.
            Check.ReturnKind=Entry.Kind==EQuakeBotNavTraversal::Swim ? EQuakeBotNavTraversal::Walk : EQuakeBotNavTraversal::Swim;
            Check.bReturns=Walk(Entry.To,Entry.From,Check.ReturnKind,Check.ReturnBounds);
        }
        Out.Entries=MoveTemp(Entries);
        return Out;
    });
    return true;
}

void FQuakeBotRoster::TakeMemory(FRemembered&& Remembered)
{
    bMemoryReady=true;
    auto* Trace=Game.GetMap()->GetTrace(); FString Error;
    TUniquePtr<FQuakeCHullTrace::FStaticSnapshot> WaterSnapshot;
    bool bTriedWaterSnapshot=false;
    auto Revalidate=[&](const FVector& From,const FVector& To,EQuakeBotNavTraversal Kind,FBox& Bounds) {
        bool bArrived=false,bWater=false;
        if (Kind==EQuakeBotNavTraversal::Swim)
        {
            if (!bTriedWaterSnapshot) { bTriedWaterSnapshot=true; WaterSnapshot=Trace->CaptureStaticSnapshot(Error); }
            return WaterSnapshot && FQuakeBotWalkProbe::SimulateSwim(*WaterSnapshot,From+FVector(0,0,24),To+FVector(0,0,24),
                bArrived,bWater,Bounds,Error) && bArrived && bWater && Bounds.IsValid;
        }
        return FQuakeBotWalkProbe::Simulate(*Trace,From+FVector(0,0,24),To+FVector(0,0,24),
            bArrived,Error,0,&Bounds,&bWater) && bArrived && !bWater && Bounds.IsValid;
    };
    struct FCheckedReturn { FBox Bounds; EQuakeBotNavTraversal Kind; };
    TMap<int32,FCheckedReturn> CheckedReturns;
    const auto& Entries=Remembered.Entries;
    for (int32 E=0; E<Entries.Num(); ++E)
    {
        const auto& Entry=Entries[E]; const auto& Check=Remembered.Checks[E];
        // Recreate indices only after the exact map/graph/physics identity
        // matches and a new static simulation succeeds. Dynamic blockers and
        // trigger effects are checked by the usual navigator on every use.
        int32 Needed=0; bool bLearnedEndpoints=false;
        for (const FVector Floor : {Entry.From,Entry.To})
        {
            bool bExisting=false;
            for (int32 I=0; I<Graph.GetNodes().Num(); ++I)
                if (Fit.NodeClear[I] && Graph.GetNodes()[I].Origin.Equals(Floor,1.0))
                { bExisting=true; bLearnedEndpoints |= I>=BaseNodeCount; break; }
            if (!bExisting) ++Needed;
        }
        if (Graph.GetNodes().Num()+Needed>16384) continue;
        // Walked on the worker (BeginMemory).
        if (!Check.bWalks) continue;
        const FBox Bounds=Check.Bounds;
        const bool bNeedsReturn=Entry.Kind==EQuakeBotNavTraversal::Swim || Needed>0 || bLearnedEndpoints;
        if (bNeedsReturn && !Check.bReturns) continue;
        const int32 From=Graph.AddLearnedNode(Entry.From,Fit),To=Graph.AddLearnedNode(Entry.To,Fit);
        if (SharedNavigation.AddScoutedWalk(Graph,From,To,Bounds,Entry.Traversals,Entry.Kind))
        {
            ++LoadedWalks;
            if (bNeedsReturn) CheckedReturns.Add(SharedNavigation.GetScoutedWalks(Graph).Num()-1,{Check.ReturnBounds,Check.ReturnKind});
        }
    }
    // A saved direction may end at newly reconstructed coverage. Revalidate a
    // return candidate so a read-only snapshot cannot strand a bot there merely
    // because that reverse direction had not yet been walked before shutdown.
    // It remains unverified and is never saved until a client completes it.
    const auto Imported=SharedNavigation.GetScoutedWalks(Graph);
    for (int32 I=0; I<Imported.Num(); ++I)
    {
        const auto& Walk=Imported[I];
        if (Walk.Kind==EQuakeBotNavTraversal::Walk && Walk.From<BaseNodeCount && Walk.To<BaseNodeCount) continue;
        const auto& Walks=SharedNavigation.GetScoutedWalks(Graph);
        if (Walks.ContainsByPredicate([&](const auto& Other) { return Other.From==Walk.To && Other.To==Walk.From; })) continue;
        FBox Bounds(ForceInit);
        const FCheckedReturn* CheckedReturn=CheckedReturns.Find(I);
        if (CheckedReturn) Bounds=CheckedReturn->Bounds;
        if (CheckedReturn || Revalidate(Graph.GetNodes()[Walk.To].Origin,Graph.GetNodes()[Walk.From].Origin,Walk.Kind,Bounds))
            SharedNavigation.AddScoutedWalk(Graph,Walk.To,Walk.From,Bounds,0,CheckedReturn ? CheckedReturn->Kind : Walk.Kind);
    }
    MemoryStatus=TEXT("loaded and revalidated");
    UE_LOG(LogTemp,Display,TEXT("Bot memory %s: loaded %d/%d successful routes"),*MemoryIdentity.MapName,LoadedWalks,Entries.Num());
}

void FQuakeBotRoster::SaveMemory()
{
    if (!bMemoryReady || !MemorySettings.CanSave() || SharedNavigation.GetRevision()==SavedRevision) return;
    if (MemoryClearEpoch!=FQuakeBotNavMemory::GetClearEpoch(MemoryIdentity.MapName))
    { MemoryStatus=TEXT("cleared; reload to save again"); bMemoryReady=false; return; }
    if (MovementHash()!=MemoryIdentity.MovementHash)
    { MemoryStatus=TEXT("physics changed; save suppressed"); bMemoryReady=false; return; }
    const auto& Walks=SharedNavigation.GetScoutedWalks(Graph);
    TArray<int32> Selected;
    for (int32 I=0; I<Walks.Num(); ++I) if (Walks[I].Traversals>0) Selected.Add(I);
    Selected.Sort([&](int32 A,int32 B) { return Walks[A].Traversals>Walks[B].Traversals; });
    if (Selected.Num()>FQuakeBotNavMemory::MaxEntries) Selected.SetNum(FQuakeBotNavMemory::MaxEntries);
    TArray<FQuakeBotNavMemory::FEntry> Entries;
    Entries.Reserve(Selected.Num());
    for (const int32 I : Selected)
    {
        const auto& Walk=Walks[I];
        Entries.Add({Graph.GetNodes()[Walk.From].Origin,Graph.GetNodes()[Walk.To].Origin,Walk.Bounds,Walk.Traversals,Walk.Kind});
    }
    FString Error;
    if (!FQuakeBotNavMemory::Save(MemoryIdentity,Entries,Error,MemoryDirectory))
    { MemoryStatus=TEXT("save failed"); UE_LOG(LogTemp,Warning,TEXT("Bot memory save failed: %s"),*Error); return; }
    if (AutoTrainingCoverage)
    {
        AutoTrainingCoverage->SavedWalks.Init(false,Walks.Num());
        for (const int32 I : Selected) AutoTrainingCoverage->SavedWalks[I]=true;
    }
    SavedRevision=SharedNavigation.GetRevision();
    MemoryStatus=FString::Printf(TEXT("saved %d successful routes"),Entries.Num());
    UE_LOG(LogTemp,Display,TEXT("Bot memory %s: %s"),*MemoryIdentity.MapName,*MemoryStatus);
}

bool FQuakeBotRoster::CanScout(TOptional<FVector> Focus) const
{
    const auto& Walks=SharedNavigation.GetScoutedWalks(Graph);
    if (!MemorySettings.bLearning || ScoutTask.IsValid() || Graph.GetNodes().Num()>16384 || RuntimeScoutWalks>=1024 ||
        Walks.Num()>=FQuakeBotSharedNavigation::MaxScoutedWalks || (!Focus.IsSet() && GlobalScoutWalks>=512)) return false;
    if (!Focus.IsSet()) return true;
    if (Focus->ContainsNaN() || Focus->GetAbsMax()>1000000.0) return false;
    // Existing-anchor bridges need no new nodes. The worker and admission
    // path enforce their endpoint budgets independently of this request.
    const FIntVector Cell=FQuakeBotScout::CoverageCell(Focus.GetValue());
    int32 Count=0;
    for (const auto& Walk : Walks)
        if (FQuakeBotScout::CoverageCell(Graph.GetNodes()[Walk.From].Origin)==Cell && ++Count>=FQuakeBotScout::MaxCellEdges) return false;
    return true;
}

void FQuakeBotRoster::StartScout(TOptional<FVector> Focus)
{
    if (Graph.GetNodes().Num()>16384) { bSurveyExhausted=true; return; }
    if (!CanScout(Focus)) return;
    FString Error; auto Snapshot=Game.GetMap()->GetTrace()->CaptureStaticSnapshot(Error);
    if (!Snapshot) { UE_LOG(LogTemp,Warning,TEXT("Bot scout unavailable: %s"),*Error); return; }
    TArray<FVector> Nodes; TArray<TPair<int32,int32>> Links;
    for (int32 From=0; From<Graph.GetNodes().Num(); ++From)
    {
        const auto& Node=Graph.GetNodes()[From]; Nodes.Add(Node.Origin);
        for (int32 I=0; I<Node.LinkCount; ++I) Links.Emplace(From,Graph.GetLinks()[Node.FirstLink+I].Target);
    }
    for (const auto& Walk : SharedNavigation.GetScoutedWalks(Graph)) Links.Emplace(Walk.From,Walk.To);
    ScoutBaseNodes=Nodes.Num(); bFocusedScout=Focus.IsSet();
    ScoutCancel=MakeShared<FQuakeBotScout::FCancel,ESPMode::ThreadSafe>();
    ScoutTask=FQuakeBotScout::Begin(MoveTemp(Snapshot),MoveTemp(Nodes),
        MoveTemp(Links),Focus.IsSet() ? 1024 : 256,ScoutCancel.ToSharedRef(),ScoutCursor,Focus,Fit.NodeClear);
}

void FQuakeBotRoster::AcceptScout(FQuakeBotScout::FResult&& Result)
{
    if (Result.bCanceled || !Result.Error.IsEmpty())
    { UE_LOG(LogTemp,Display,TEXT("Bot scout discarded: %s"),*Result.Error); return; }
    if (!bFocusedScout) { ScoutCursor=Result.NextCursor; bSurveyExhausted=Result.bExhausted; }
    auto PairKey=[](int32 From,int32 To) { return (uint64(uint32(From))<<32)|uint32(To); };
    TMap<FIntVector,int32> CellEdges;
    TSet<uint64> Existing;
    for (const auto& Walk : SharedNavigation.GetScoutedWalks(Graph))
    {
        ++CellEdges.FindOrAdd(FQuakeBotScout::CoverageCell(Graph.GetNodes()[Walk.From].Origin));
        Existing.Add(PairKey(Walk.From,Walk.To));
    }
    TMap<int32,int32> Remap;
    auto Position=[&](int32 Index)->const FVector* {
        if (Index<ScoutBaseNodes) return Graph.GetNodes().IsValidIndex(Index) ? &Graph.GetNodes()[Index].Origin : nullptr;
        const int32 AddedIndex=Index-ScoutBaseNodes;
        return Result.AddedNodes.IsValidIndex(AddedIndex) ? &Result.AddedNodes[AddedIndex] : nullptr;
    };
    auto Valid=[&](const FQuakeBotScout::FCandidate& Candidate) {
        const FVector* From=Position(Candidate.From); const FVector* To=Position(Candidate.To);
        const FBox& Bounds=Candidate.Bounds;
        return From && To && Candidate.From!=Candidate.To && !From->ContainsNaN() && !To->ContainsNaN() &&
            From->GetAbsMax()<=1000000.0 && To->GetAbsMax()<=1000000.0 &&
            (Candidate.Kind==EQuakeBotNavTraversal::Walk || Candidate.Kind==EQuakeBotNavTraversal::Swim) &&
            Bounds.IsValid && !Bounds.Min.ContainsNaN() && !Bounds.Max.ContainsNaN() &&
            Bounds.Min.GetAbsMax()<=MAX_flt && Bounds.Max.GetAbsMax()<=MAX_flt &&
            Bounds.Min.X<=Bounds.Max.X && Bounds.Min.Y<=Bounds.Max.Y && Bounds.Min.Z<=Bounds.Max.Z &&
            Bounds.IsInsideOrOn(*From+FVector(0,0,24)) && Bounds.ExpandBy(24).IsInsideOrOn(*To+FVector(0,0,24));
    };
    auto KnownIndex=[&](int32 Index) { const int32* Found=Remap.Find(Index); return Index<ScoutBaseNodes ? Index : Found ? *Found : INDEX_NONE; };
    auto IsExisting=[&](int32 From,int32 To) { return Existing.Contains(PairKey(KnownIndex(From),KnownIndex(To))); };
    auto Resolve=[&](int32 Index)->int32 {
        if (Index<ScoutBaseNodes) return Fit.NodeClear.IsValidIndex(Index) && Fit.NodeClear[Index] ? Index : INDEX_NONE;
        if (const int32* Found=Remap.Find(Index)) return *Found;
        const int32 AddedIndex=Index-ScoutBaseNodes;
        if (!Result.AddedNodes.IsValidIndex(AddedIndex) || RuntimeScoutNodes>=512) return INDEX_NONE;
        const int32 Node=Graph.AddLearnedNode(Result.AddedNodes[AddedIndex],Fit);
        if (Node!=INDEX_NONE) { Remap.Add(Index,Node); ++RuntimeScoutNodes; }
        return Node;
    };
    int32 Added=0,Swims=0;
    TMap<uint64,int32> CandidateIndices;
    for (int32 I=0; I<Result.Candidates.Num(); ++I) CandidateIndices.Add(PairKey(Result.Candidates[I].From,Result.Candidates[I].To),I);
    for (const auto& Candidate : Result.Candidates)
    {
        if (Added>=FQuakeBotScout::MaxBatchEdges || RuntimeScoutWalks>=1024 ||
            (!bFocusedScout && GlobalScoutWalks>=512)) break;
        if (!Valid(Candidate)) continue;
        const bool bNewEndpoints=Candidate.From>=ScoutBaseNodes || Candidate.To>=ScoutBaseNodes;
        const FQuakeBotScout::FCandidate* Reverse=nullptr;
        if (const int32* Index=CandidateIndices.Find(PairKey(Candidate.To,Candidate.From))) Reverse=&Result.Candidates[*Index];
        const bool bPairRequired=(bFocusedScout && bNewEndpoints) || Candidate.Kind==EQuakeBotNavTraversal::Swim ||
            (Reverse && Reverse->Kind==EQuakeBotNavTraversal::Swim);
        if (bPairRequired)
        {
            // Admit a new floor's way out and way back together, including at
            // the overlay limit. A half-admitted pair would create a dead end.
            if (Candidate.From>Candidate.To) continue;
            if (!Reverse || !Valid(*Reverse)) continue;
        }
        else Reverse=nullptr;
        const int32 ForwardNeeded=IsExisting(Candidate.From,Candidate.To) ? 0 : 1;
        const int32 ReverseNeeded=Reverse && !IsExisting(Candidate.To,Candidate.From) ? 1 : 0;
        const int32 EdgesNeeded=ForwardNeeded+ReverseNeeded;
        if (EdgesNeeded==0 || Added+EdgesNeeded>FQuakeBotScout::MaxBatchEdges || RuntimeScoutWalks+EdgesNeeded>1024 ||
            (!bFocusedScout && GlobalScoutWalks+EdgesNeeded>512) ||
            SharedNavigation.GetScoutedWalks(Graph).Num()+EdgesNeeded>FQuakeBotSharedNavigation::MaxScoutedWalks) continue;
        const FIntVector FromCell=FQuakeBotScout::CoverageCell(*Position(Candidate.From)),ToCell=FQuakeBotScout::CoverageCell(*Position(Candidate.To));
        if (CellEdges.FindRef(FromCell)+ForwardNeeded+(FromCell==ToCell ? ReverseNeeded : 0)>FQuakeBotScout::MaxCellEdges ||
            (FromCell!=ToCell && CellEdges.FindRef(ToCell)+ReverseNeeded>FQuakeBotScout::MaxCellEdges)) continue;
        if ((Candidate.From<ScoutBaseNodes && (!Fit.NodeClear.IsValidIndex(Candidate.From) || !Fit.NodeClear[Candidate.From])) ||
            (Candidate.To<ScoutBaseNodes && (!Fit.NodeClear.IsValidIndex(Candidate.To) || !Fit.NodeClear[Candidate.To]))) continue;
        // The worker publishes expansion in anchor-first order. If a parent
        // pair was clipped by a quota, do not import its disconnected children.
        if (Candidate.From>=ScoutBaseNodes && Candidate.To>=ScoutBaseNodes &&
            !Remap.Contains(Candidate.From) && !Remap.Contains(Candidate.To)) continue;
        const int32 Needed=(Candidate.From>=ScoutBaseNodes && !Remap.Contains(Candidate.From) ? 1 : 0)+
            (Candidate.To>=ScoutBaseNodes && !Remap.Contains(Candidate.To) ? 1 : 0);
        if (RuntimeScoutNodes+Needed>512 || Remap.Num()+Needed>FQuakeBotScout::MaxBatchNodes || Graph.GetNodes().Num()+Needed>16384) continue;
        const int32 From=Resolve(Candidate.From),To=Resolve(Candidate.To);
        auto Add=[&](int32 A,int32 B,const FQuakeBotScout::FCandidate& Edge,const FIntVector& Cell) {
            if (!SharedNavigation.AddScoutedWalk(Graph,A,B,Edge.Bounds,0,Edge.Kind)) return;
            ++Added; ++RuntimeScoutWalks; if (!bFocusedScout) ++GlobalScoutWalks;
            ++CellEdges.FindOrAdd(Cell); Existing.Add(PairKey(A,B));
            if (Edge.Kind==EQuakeBotNavTraversal::Swim) ++Swims;
        };
        if (ForwardNeeded) Add(From,To,Candidate,FromCell);
        if (ReverseNeeded) Add(To,From,*Reverse,ToCell);
    }
    if (!Remap.IsEmpty()) { ScoutCursor=0; bSurveyExhausted=false; }
    UE_LOG(LogTemp,Display,TEXT("Bot scout: %d proposals (%d swims), %d new nodes from %d probes (%s)"),Added,Swims,Remap.Num(),Result.Probed,
        bFocusedScout ? TEXT("local discovery") : TEXT("continuing survey"));
}
