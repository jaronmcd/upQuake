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
#include "QuakeBotMapNavigation.h"
#include "QuakeBotPickups.h"
#include "QuakeCUserMove.h"
#include "QuakeBotGeneratedNav.h"
#include "QuakeCGameWorld.h"
#include "QuakeCMapWorld.h"
#include "QuakeCServer.h"
#include "QuakeClient.h"
#include "QuakeCvars.h"
#include "QuakePak.h"
#include "Serialization/MemoryWriter.h"
#include "../sv_bots.h"

struct FQuakeBotMapNavigation::FAutoTrainingCoverage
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

FQuakeBotMapNavigation::FQuakeBotMapNavigation(FQuakeCGameWorld& InGame,int32 InPlayer,const FQuakeBotNavMemorySettings& InSettings)
    : Game(InGame),Player(InPlayer),MemorySettings(InSettings) {}
FQuakeBotMapNavigation::~FQuakeBotMapNavigation() { CancelNavigationTasks(); }

const TCHAR* FQuakeBotMapNavigation::Theirs() const
{ return Player==2 ? TEXT(" for Quake II's players") : Player==3 ? TEXT(" for Quake III's players") : TEXT(""); }

bool FQuakeBotMapNavigation::Start(const FString& MapName,bool bForceGenerated,FString& Error)
{
    const FQuakeCUserMove::FPlaying Playing(Player);
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map->GetOwnershipServer();
    MemoryIdentity={}; MemoryIdentity.MapName=MapName.ToLower(); MemoryIdentity.Player=Player;
    MemoryClearEpoch=FQuakeBotNavMemory::GetClearEpoch(MapName);
    if (AutoTrainingCoverage) AutoTrainingCoverage->CaptureTime=Server->GetTime()+.5f;
    if (!bForceGenerated && Graph.LoadForMap(MapName,*Map->GetTrace(),Fit,Error,Server)) return Prepare(Error);
    if (!Error.IsEmpty() && !Error.StartsWith(TEXT("No navigation data")))
        UE_LOG(LogTemp,Display,TEXT("Bot navigation file for %s refused (%s); making it at load"),*MapName,*Error);
    // Let delayed QuakeC spawn thinks establish pickups and triggers before
    // capturing the immutable worker inputs. No world object crosses threads.
    State=EState::Waiting;
    CaptureTime=Server->GetTime()+.5f; Error.Reset();
    FQuakeClient::Get().Print(FString::Printf(TEXT("Generating bot navigation%s for this map...\n"),Theirs()));
    return true;
}

bool FQuakeBotMapNavigation::Prepare(FString& Error)
{
    FQuakeCServer* Server=Game.GetMap()->GetOwnershipServer();
    if (!Teleports.Build(Graph,*Server,Error)) return false;
    // Every lift link must match a unique live plat; generated links also
    // carry their own captured entity and safety metadata.
    if (!Platforms.Build(Graph,*Server,Error)) return false;
    SharedNavigation.Reset(Graph,MemorySettings.bLearning);
    BaseNodeCount=Graph.GetNodes().Num();
    State=BeginMemory() ? EState::Remembering : EState::Ready;
    return true;
}

bool FQuakeBotMapNavigation::Advance(FString& Error)
{
    const FQuakeCUserMove::FPlaying Playing(Player);
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer* Server=Map ? Map->GetOwnershipServer() : nullptr;
    if (!Game.IsActive() || !Map || !Server || !Map->GetTrace()) { Error=TEXT("Bot navigation lost its game world"); return false; }
    if (State==EState::Remembering)
    {
        if (!MemoryTask.IsValid()) { Error=TEXT("Saved bot navigation check is unavailable"); return false; }
        if (!MemoryTask.IsCompleted()) return true;
        FRemembered Remembered=MoveTemp(MemoryTask.GetResult());
        MemoryTask={};
        TakeMemory(MoveTemp(Remembered));
        State=EState::Ready;
    }
    else if (State==EState::Waiting)
    {
        if (Server->GetTime()<CaptureTime) return true;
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
        State=EState::Running;
    }
    else if (State==EState::Running)
    {
        if (!GenerationTask.IsValid()) { Error=TEXT("Generated navigation worker is unavailable"); return false; }
        if (!GenerationTask.IsCompleted()) return true;
        auto Result=MoveTemp(GenerationTask.GetResult());
        GenerationTask={};
        GenerationCancel.Reset();
        if (!Graph.LoadGenerated(Result,Error,&Fit)) return false;
        UE_LOG(LogTemp,Display,TEXT("Generated bot navigation for %s: %d ways out of water"),*MemoryIdentity.MapName,Result.Stats.WaterExits);
        // Told when the bots start: the routes they remember count among its nodes.
        GeneratedNotice=TPair<FString,bool>(MemoryIdentity.MapName,Result.bLimited);
        return Prepare(Error);
    }
    return true;
}

void FQuakeBotMapNavigation::Begin()
{
    const FQuakeCUserMove::FPlaying Playing(Player);
    if (AutoTrainingCoverage)
    {
        const auto& Walks=SharedNavigation.GetScoutedWalks(Graph);
        AutoTrainingCoverage->ImportedWalks.Init(false,Walks.Num());
        for (int32 I=0; I<Walks.Num(); ++I) AutoTrainingCoverage->ImportedWalks[I]=Walks[I].Traversals>0;
    }
    AnnounceGenerated();
    if (MemorySettings.bLearning) StartScout();
}

bool FQuakeBotMapNavigation::Cover(int32 Joined)
{
    const FQuakeCUserMove::FPlaying Playing(Player);
    if (!AutoTrainingCoverage) return true;
    FQuakeCMapWorld* Map=Game.GetMap(); FQuakeCServer& Server=*Map->GetOwnershipServer();
    const float Time=Server.GetTime();
    if (!AutoTrainingCoverage->Stats.bKnown)
    {
        if (Time<AutoTrainingCoverage->CaptureTime) return false;
        CaptureAutoTrainingCoverage(Server,*Map->GetTrace());
    }
    else if (Time>=AutoTrainingCoverage->NextSample)
    {
        ObserveAutoTrainingCoverage(Server,*Map->GetTrace(),Joined);
        AutoTrainingCoverage->NextSample=Time+.1f;
    }
    return true;
}

bool FQuakeBotMapNavigation::BeginFrame(FString& Error)
{
    const FQuakeCUserMove::FPlaying Playing(Player);
    if (ScoutTask.IsValid() && ScoutTask.IsCompleted())
    {
        auto Result=MoveTemp(ScoutTask.GetResult());
        ScoutTask={};
        ScoutCancel.Reset();
        AcceptScout(MoveTemp(Result));
    }
    if (!Graph.RefreshReachability(*Game.GetMap()->GetOwnershipServer(),Fit,Error,&Teleports,&Platforms)) return false;
    SharedNavigation.BeginFrame();
    return true;
}

void FQuakeBotMapNavigation::EndFrame(float Time)
{
    const FQuakeCUserMove::FPlaying Playing(Player);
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
}

void FQuakeBotMapNavigation::Stop()
{
    const FQuakeCUserMove::FPlaying Playing(Player);
    CancelNavigationTasks();
    SaveMemory(); bMemoryReady=false;
    if (AutoTrainingCoverage) DisableAutoTrainingCoverage();
    SharedNavigation.BeginFrame();
}

FString FQuakeBotMapNavigation::Describe() const
{
    int32 Swims=0;
    for (const auto& Walk : SharedNavigation.GetScoutedWalks(Graph)) if (Walk.Kind==EQuakeBotNavTraversal::Swim) ++Swims;
    return FString::Printf(TEXT("memory %d learning %s | %s | loaded %d routes, %d swim links, %d local nodes"),
        static_cast<int32>(MemorySettings.Mode),MemorySettings.bLearning ? TEXT("on") : TEXT("off"),*MemoryStatus,
        LoadedWalks,Swims,Graph.GetNodes().Num()-BaseNodeCount);
}

void FQuakeBotMapNavigation::EnableAutoTrainingCoverage(const FQuakeAutoTrainingCoverage::FStats& Previous)
{
    AutoTrainingCoverage=MakeUnique<FAutoTrainingCoverage>();
    AutoTrainingCoverage->Previous=Previous;
}

FQuakeAutoTrainingCoverage::FStats FQuakeBotMapNavigation::GetAutoTrainingCoverage() const
{
    if (!AutoTrainingCoverage) return {};
    auto Stats=AutoTrainingCoverage->Stats;
    for (TConstSetBitIterator<> It(AutoTrainingCoverage->Visited); It; ++It) Stats.VerifiedGoals.Add(It.GetIndex());
    Stats.Verified=Stats.VerifiedGoals.Num();
    return Stats;
}

FQuakeAutoTrainingCoverage::FStats FQuakeBotMapNavigation::FinishAutoTrainingCoverage(TArray<FQuakeAutoTrainingCoverage::FLink>& OutLinks)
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

void FQuakeBotMapNavigation::DisableAutoTrainingCoverage()
{
    AutoTrainingCoverage.Reset();
    SharedNavigation.SetAutoTrainingGoals(0);
}

void FQuakeBotMapNavigation::CancelNavigationTasks()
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
    State=EState::None;
}

FString FQuakeBotMapNavigation::MovementHash() const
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
    if (Player) Text+=FString::Printf(TEXT("player=%d;water-exit=3;"),Player);
    TArray<uint8> Program;
    if (!FQuakePak::ReadEntry(FQuakePak::GetDataDirectory(),TEXT("progs.dat"),Program)) return FString();
    Text+=FQuakeBotNavMemory::HashBytes(Program);
    FTCHARToUTF8 Utf8(*Text);
    return FQuakeBotNavMemory::HashBytes(MakeArrayView(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length()));
}

void FQuakeBotMapNavigation::CaptureAutoTrainingCoverage(FQuakeCServer& Server,const FQuakeCHullTrace& Trace)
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
            if (!Class || !FQuakeBotPickups::IsPickup(*Class)) continue;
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

void FQuakeBotMapNavigation::ObserveAutoTrainingCoverage(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Joined)
{
    auto& Coverage=*AutoTrainingCoverage;
    if (Coverage.Visited.Find(false)==INDEX_NONE) return;
    const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    FQuakeCDefinition Origin,Health,Deferred;
    if (!Program.FindField(TEXT("origin"),Origin) || !Program.FindField(TEXT("health"),Health)) return;
    const bool bHasDeferred=Program.FindField(TEXT("spawn_deferred"),Deferred);
    FString Error;
    for (int32 Entity=2; Entity<=Joined+1; ++Entity)
    {
        if (BotSV_BotGame(Entity)!=Player) continue;	// another game's movement proves nothing of this one's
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

void FQuakeBotMapNavigation::VisitAutoTrainingGoals(const FVector& Position,const FQuakeCHullTrace& Trace,int32 IgnoredEntity)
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

void FQuakeBotMapNavigation::ScoutAutoTrainingCoverage(float Time)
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

void FQuakeBotMapNavigation::AnnounceGenerated()
{
    if (!GeneratedNotice) return;
    const FString MapName=GeneratedNotice->Key; const bool bLimited=GeneratedNotice->Value;
    GeneratedNotice.Reset();
    FQuakeClient::Get().Print(FString::Printf(TEXT("Generated bot navigation%s: %d nodes%s.\n"),Theirs(),Graph.GetNodes().Num(),bLimited ? TEXT(" (limited)") : TEXT("")));
    UE_LOG(LogTemp,Display,TEXT("Generated bot navigation for %s: %d nodes, %d links, limited %d"),*MapName,Graph.GetNodes().Num(),Graph.GetLinks().Num(),bLimited);
}

bool FQuakeBotMapNavigation::BeginMemory()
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
    // A folder of the match's own is a test's, which starts from what's there.
    const int32 Brain=MemoryDirectory.IsEmpty() ? FQuakeBotNavMemory::AddBrain(MemoryIdentity,Entries,FString(BotSV_BrainDir())) : 0;
    if (Brain) UE_LOG(LogTemp,Display,TEXT("Bot memory %s: %d routes came with the program"),*MemoryIdentity.MapName,Brain);
    if (Result!=FQuakeBotNavMemory::ELoadResult::Loaded && !Brain)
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
    MemoryTask=UE::Tasks::Launch(TEXT("QuakeBotMemoryCheck"),[World=Trace->CaptureStaticSnapshot(Error),Entries=MoveTemp(Entries),Player=Player]() mutable {
        const FQuakeCUserMove::FPlaying Playing(Player);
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

void FQuakeBotMapNavigation::TakeMemory(FRemembered&& Remembered)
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

void FQuakeBotMapNavigation::SaveMemory()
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

bool FQuakeBotMapNavigation::CanScout(TOptional<FVector> Focus) const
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

void FQuakeBotMapNavigation::StartScout(TOptional<FVector> Focus)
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

void FQuakeBotMapNavigation::AcceptScout(FQuakeBotScout::FResult&& Result)
{
    if (Result.Game!=Player)
    { FQuakeClient::Get().Print(FString::Printf(TEXT("Bot scout walked as game %d, not %d: discarded\n"),Result.Game,Player)); return; }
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
