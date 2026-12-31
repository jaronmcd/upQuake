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
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "../sv_bots.h"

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
    // or prefix a knob with a character name and dot to tune just that bot.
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
            FString Name,Setting;
            if (Knob.Split(TEXT("."),&Name,&Setting))
            {
                if (Name!=FQuakeBotCharacters::Get(Character).Name) continue;
                Knob=Setting;
            }
            const float Number=FMath::Clamp(FCString::Atof(*Value),0.f,1.f);
            if (!FMath::IsFinite(Number)) continue;
            if (Knob==TEXT("Aggression")) Style.Aggression=Number;
            else if (Knob==TEXT("Patience")) Style.Patience=Number;
            else if (Knob==TEXT("Range")) Style.Range=Number;
            else if (Knob==TEXT("RocketTaste")) Style.RocketTaste=Number;
            else if (Knob==TEXT("SteeringResponse")) Style.SteeringResponse=Number;
            else if (Knob==TEXT("SteeringDamping")) Style.SteeringDamping=Number;
            else if (Knob==TEXT("Composure")) Style.Composure=Number;
            else if (Knob==TEXT("PanicRecovery")) Style.PanicRecovery=Number;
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

int32 FQuakeBotRoster::ColorsFor(int32 Index)
{
    const int32 Wrapped = Index % LastWearableColor;
    return ((Wrapped + 1) << 4) | ((Wrapped * 3) % LastWearableColor + 1);
}

FQuakeBotRoster::FQuakeBotRoster(FQuakeCGameWorld& InGame) : Game(InGame) {}
FQuakeBotRoster::~FQuakeBotRoster() { FString Ignored; Stop(Ignored); }

// Of the first bot's navigation: training measures one game's.
FQuakeAutoTrainingCoverage::FStats FQuakeBotRoster::GetAutoTrainingCoverage() const
{ return Navigations.IsEmpty() ? FQuakeAutoTrainingCoverage::FStats{} : Navigations[0]->GetAutoTrainingCoverage(); }

FQuakeAutoTrainingCoverage::FStats FQuakeBotRoster::FinishAutoTrainingCoverage(TArray<FQuakeAutoTrainingCoverage::FLink>& OutLinks)
{
    OutLinks.Reset();
    return Navigations.IsEmpty() ? FQuakeAutoTrainingCoverage::FStats{} : Navigations[0]->FinishAutoTrainingCoverage(OutLinks);
}

bool FQuakeBotRoster::GetDebugLines(int32 Entity,TArray<FString>& Out) const
{
    Out.Reset();
    FQuakeBotDebugSnapshot Snapshot;
    if (!GetDebugSnapshot(Entity,Snapshot)) return false;
    Out=MoveTemp(Snapshot.Lines);
    return true;
}
bool FQuakeBotRoster::FindDoubleJump(int32 Entity,int32 Which,FVector& OutStart) const
{
    const int32 Index=Entity-2;
    return Clients.IsValidIndex(Index) && Clients[Index] && Clients[Index]->FindDoubleJump(Which,OutStart);
}

void FQuakeBotRoster::TryDoubleJump(int32 Entity,int32 Which)
{
    const int32 Index=Entity-2;
    if (Clients.IsValidIndex(Index) && Clients[Index]) Clients[Index]->TryDoubleJump(Which);
}

bool FQuakeBotRoster::TryRocketJump(int32 Entity)
{
    const int32 Index=Entity-2;
    if (!Clients.IsValidIndex(Index) || !Clients[Index]) return false;
    Clients[Index]->TryRocketJump(); return true;
}

bool FQuakeBotRoster::GetDebugSnapshot(int32 Entity,FQuakeBotDebugSnapshot& Out,bool bDetails) const
{
    Out = FQuakeBotDebugSnapshot();
    const int32 Index = Entity - 2;
    // A bot waiting for a free spawn point holds no client to describe.
    if (Index >= JoinedClients) return false;
    if (!Clients.IsValidIndex(Index) || !Clients[Index] || !Clients[Index]->GetDebugSnapshot(Out,bDetails)) return false;
    if (bDetails && Out.bAlive)
        if (const FQuakeBotMapNavigation* Navigation=NavigationFor(Entity)) Out.Lines.Add(Navigation->Describe());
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
    MatchMap=MapName.ToLower();
    // Routes go by how a player moves: a navigation for each game its bots
    // may play, those yet to be added too.
    Navigations.Reset();
    for (int32 Entity=2; Entity<=Server->GetMaxClients() && Entity<2+FQuakeLimits::MaxBots; ++Entity)
        if (!NavigationFor(Entity)) Navigations.Add(MakeUnique<FQuakeBotMapNavigation>(Game,BotSV_BotGame(Entity),MemorySettings));
    if (CoverageBefore.IsSet()) { Navigations[0]->EnableAutoTrainingCoverage(CoverageBefore.GetValue()); CoverageBefore.Reset(); }
    // sv_botnavfiles 0 makes every map's navigation at load, file or not.
    if (FQuakeCvars::Get().GetFloat(TEXT("sv_botnavfiles"),1.f)==0.f) bForceGenerated=true;
    for (const auto& Navigation : Navigations) if (!Navigation->Start(MapName,bForceGenerated,Error)) return false;
    if (NavigationsReady()) return FinishClients(Count,Skills,Error);
    // The bots join from Think when it's done.
    bGenerating=true; GenerationCount=Count;
    GenerationSkills.Reset(); for (float Skill : Skills) GenerationSkills.Add(Skill);
    return true;
}

FQuakeBotMapNavigation* FQuakeBotRoster::NavigationFor(int32 Entity) const
{
    const int32 Player=BotSV_BotGame(Entity);
    for (const auto& Navigation : Navigations) if (Navigation->GetPlayer()==Player) return Navigation.Get();
    return nullptr;
}

bool FQuakeBotRoster::NavigationsReady() const
{
    for (const auto& Navigation : Navigations) if (!Navigation->IsReady()) return false;
    return !Navigations.IsEmpty();
}

bool FQuakeBotRoster::AddBrain(int32 Index,float Skill,FString& Error)
{
    const int32 Entity=Index+2;
    FQuakeBotMapNavigation* Navigation=NavigationFor(Entity);
    if (!Navigation) { Error=TEXT("There is no navigation for this bot's movement"); return false; }
    Clients.Add(MakeUnique<FQuakeBotBrain>(Game,Entity,Navigation->Graph,Navigation->Fit,&Navigation->Teleports,Skill,&Navigation->Platforms,&Navigation->SharedNavigation));
    Clients.Last()->SetTacticalMap(MatchMap);
    Clients.Last()->SetStyle(StyleFor(SlotCharacters[Index],Entity));
    return true;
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
    const int32 Character=Index==SlotCharacters.Num() ? FQuakeBotCharacters::Instance().CharacterFor(Index,BotSV_BotGame(Index+2)) : INDEX_NONE;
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
    Characters.Joined(SlotCharacters[Index],MatchMap);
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
    const FString& MapName=MatchMap;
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
    const FString Path=Directory/FString::Printf(TEXT("%s-%s-%03d-%02d-%s.dem"),*MatchMap.Replace(TEXT(":"),TEXT("@")),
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

bool FQuakeBotRoster::FinishClients(int32 Count,TConstArrayView<float> Skills,FString& Error)
{
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Game.IsActive() || !Map || !Server || !Map->GetTrace() || !Clients.IsEmpty())
    { Error=TEXT("Native bot roster lost its game world"); return false; }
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
    for (int32 I=0; I<Count; ++I) if (!AddBrain(I,Skills.IsValidIndex(I) ? Skills[I] : -1.f,Error)) return Fail();
    // Whoever cannot have a free point yet arrives from Think instead.
    if (!JoinWaitingClients(Error)) return Fail();
    for (const auto& Navigation : Navigations) Navigation->Begin();
    return true;
}
bool FQuakeBotRoster::Think(FString& Error)
{
    if (IsGenerating())
    {
        Error.Reset();
        for (const auto& Navigation : Navigations) if (!Navigation->Advance(Error)) return false;
        if (!NavigationsReady()) return true;
        const int32 Count=GenerationCount; TArray<float> Skills=MoveTemp(GenerationSkills);
        bGenerating=false; GenerationCount=0;
        if (!FinishClients(Count,Skills,Error)) return false;
    }
    if (!Game.IsActive()) { Error=TEXT("Native bot roster is not active"); return false; }
    if (Clients.IsEmpty()) return true;
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map->GetOwnershipServer();
    const float Time=Server->GetTime();
    for (const auto& Navigation : Navigations) if (!Navigation->Cover(JoinedClients)) return true;
    if (!JoinWaitingClients(Error)) return false;
    UpdateCareers();
    for (const auto& Navigation : Navigations) if (!Navigation->BeginFrame(Error)) return false;
    // A bot still waiting for a spawn point has no client to drive.
    if (JoinedClients>0)
    {
        const int32 Turn=PlanningTurn%JoinedClients;
        for (int32 I=0; I<JoinedClients; ++I)
        {
            const FQuakeCUserMove::FPlaying Playing(BotSV_BotGame(I+2));
            if (!Clients[I]->Think(Error,I==Turn)) return false;
        }
        PlanningTurn=(Turn+1)%JoinedClients;
    }
    for (const auto& Navigation : Navigations) Navigation->EndFrame(Time);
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
    if (!AddBrain(Index,-1.f,Error)) return false;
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

bool FQuakeBotRoster::Stop(FString& Error)
{
    Error.Reset();
    bGenerating=false; GenerationCount=0; GenerationSkills.Reset();
    for (const auto& Navigation : Navigations) Navigation->Stop();
    UpdateCareers(); FQuakeBotCharacters::Instance().Save();
    CareerFrags.Reset(); CareerAlive.Reset(); CareerTime=-1.f; NextProfileSave=0.f;
    PeriodFrags.Reset(); PeriodDeaths.Reset(); PeriodTime.Reset(); PeriodStart=-1.f;
    const int32 Count=JoinedClients; Clients.Empty(); PlanningTurn=0; Navigations.Reset();
    JoinedClients=0; JoinWaitSince=-1.f; SpawnSpots.Reset();
    for (int32 Entity=Count+1; Entity>=2; --Entity) StopDemo(Entity);
    if (!Game.IsActive()) { bOwnsTransitions=false; return true; }
    if (bOwnsTransitions && !Game.SetLocalBotTransitions(false,Count,Error)) return false;
    bOwnsTransitions=false;
    for (int32 Entity=Count+1; Entity>=2; --Entity)
        if (!Game.RemoveScriptedClient(Entity,Error)) return false;
    return true;
}
