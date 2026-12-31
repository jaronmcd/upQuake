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
#include "QuakeBotNavigation.h"
#include "Algo/Reverse.h"
#include "QuakeCHullTrace.h"
#include "QuakeCServer.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeBotButtons.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotTeleports.h"
#include "QuakePak.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include <queue>
#include <vector>

int32 FQuakeBotNavigation::AddLearnedNode(const FVector& Floor,FWorldFit& Fit)
{
    if (!Fit.bCompatible || Fit.NodeClear.Num()!=Nodes.Num() || Floor.ContainsNaN() || Floor.GetAbsMax()>1000000.0) return INDEX_NONE;
    for (int32 I=0; I<Nodes.Num(); ++I)
        if (Fit.NodeClear[I] && Nodes[I].Origin.Equals(Floor,1.0)) return I;
    if (Nodes.Num()>=16384) return INDEX_NONE;
    FNode Node; Node.Origin=Floor; Node.FirstLink=Links.Num(); Node.bLearned=true;
    const int32 Index=Nodes.Add(Node); Fit.NodeClear.Add(1); ++Fit.Nodes; ++Fit.ClearNodes;
    return Index;
}

namespace
{
    struct FReader
    {
        TConstArrayView<uint8> Bytes; int64 Offset=0;
        bool U16(uint16& Out) { if (Offset+2>Bytes.Num()) return false; Out=static_cast<uint16>(Bytes[Offset]|(uint16(Bytes[Offset+1])<<8)); Offset+=2; return true; }
        bool U32(uint32& Out) { if (Offset+4>Bytes.Num()) return false; Out=uint32(Bytes[Offset])|(uint32(Bytes[Offset+1])<<8)|(uint32(Bytes[Offset+2])<<16)|(uint32(Bytes[Offset+3])<<24); Offset+=4; return true; }
        bool Float(float& Out) { uint32 Word=0; if (!U32(Word)) return false; FMemory::Memcpy(&Out,&Word,4); return FMath::IsFinite(Out); }
        bool Vector(FVector& Out) { float X,Y,Z; if (!Float(X)||!Float(Y)||!Float(Z)) return false; Out=FVector(X,Y,Z); return true; }
    };

    // False only when a field cannot be read. bKnown reports a solid BSP
    // brush that is not moving, has no move scheduled, and whose touch has no
    // effect in stock QuakeC; a key door's touch can open it.
    bool InspectKnownBrush(FQuakeCServer& Server,int32 Entity,FBox& OutBounds,bool& bKnown,FString& Error)
    {
        bKnown=false; auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
        FQuakeCDefinition Solid,Min,Max,Touch,Items,Velocity,NextThink,ThinkField;
        if (!Program.FindField(TEXT("solid"),Solid) || !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max) ||
            !Program.FindField(TEXT("touch"),Touch) || !Program.FindField(TEXT("items"),Items) || !Program.FindField(TEXT("velocity"),Velocity) ||
            !Program.FindField(TEXT("nextthink"),NextThink) || !Program.FindField(TEXT("think"),ThinkField)) return true;
        auto Number=[&](const FQuakeCDefinition& Field,float& Out) {
            uint32 Word=0; if (!Host.ReadEntityField(Entity,Field.Offset,1,&Word,Error)) return false;
            FMemory::Memcpy(&Out,&Word,sizeof(Out)); return true;
        };
        auto Vector=[&](const FQuakeCDefinition& Field,FVector& Out) {
            uint32 Words[3]; float V[3]; if (!Host.ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
            FMemory::Memcpy(V,Words,sizeof(V)); Out=FVector(V[0],V[1],V[2]); return true;
        };
        float Solidity=0; FVector A,B,Speed;
        if (!Number(Solid,Solidity)) return false;
        if (Solidity!=4.f) return true;
        if (!Vector(Min,A) || !Vector(Max,B) || !Vector(Velocity,Speed)) return false;
        if (A.ContainsNaN() || B.ContainsNaN() || A.X>B.X || A.Y>B.Y || A.Z>B.Z || !Speed.IsZero()) return true;
        float ItemBits=0,Think=0; uint32 TouchWord=0,ThinkWord=0;
        if (!Number(Items,ItemBits) || !Number(NextThink,Think) || !Host.ReadEntityField(Entity,Touch.Offset,1,&TouchWord,Error) ||
            !Host.ReadEntityField(Entity,ThinkField.Offset,1,&ThinkWord,Error)) return false;
        auto Is=[&](uint32 Word,const TCHAR* Name) { const int32 Function=Program.FindFunction(Name); return Function>0 && Word==static_cast<uint32>(Function); };
        // The server clears nextthink before it runs a think, so any positive
        // value, even an overdue one, is a callback still to come that may
        // start a move. Navigation is screened as a map spawns, while stock
        // doors still wait to run LinkDoors, which pairs them and spawns
        // trigger fields but never moves a brush.
        if (!FMath::IsFinite(Think) || (Think>0.f && !Is(ThinkWord,TEXT("LinkDoors")))) return true;
        if (TouchWord!=0 && !Is(TouchWord,TEXT("SUB_Null")) && !Is(TouchWord,TEXT("secret_touch")) &&
            !(Is(TouchWord,TEXT("door_touch")) && ItemBits==0.f)) return true;
        OutBounds=FBox(A,B); bKnown=true; return true;
    }
}

bool FQuakeBotNavigation::CaptureKnownBrushes(FQuakeCServer& Server,TArray<FKnownBrush>& Out,FString& Error)
{
    Out.Reset(); auto& Host=Server.GetHost();
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FBox Brush(ForceInit); bool bKnown=false;
        if (!InspectKnownBrush(Server,Entity,Brush,bKnown,Error)) return false;
        if (bKnown) Out.Add({Entity,Host.GetEntityGeneration(Entity),Brush});
    }
    return true;
}

bool FQuakeBotNavigation::InspectAutomaticDoor(FQuakeCServer& Server,int32 Entity,FAutomaticDoor& Out,bool& bAutomatic,FString& Error)
{
    bAutomatic=false; auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    if (Entity<=Server.GetMaxClients() || Entity>=Host.GetEntityCount() || !Host.IsAlive(Entity)) return true;
    FQuakeCDefinition Class,Solid,Min,Max,Origin,Pos2,Owner,FieldRef,Touch,Think,NextThink,Health,Items,Flags,Name;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("solid"),Solid) || !Program.FindField(TEXT("absmin"),Min) ||
        !Program.FindField(TEXT("absmax"),Max) || !Program.FindField(TEXT("origin"),Origin) || !Program.FindField(TEXT("pos2"),Pos2) ||
        !Program.FindField(TEXT("owner"),Owner) || !Program.FindField(TEXT("trigger_field"),FieldRef) || !Program.FindField(TEXT("touch"),Touch) ||
        !Program.FindField(TEXT("think"),Think) || !Program.FindField(TEXT("nextthink"),NextThink) || !Program.FindField(TEXT("health"),Health) ||
        !Program.FindField(TEXT("items"),Items) || !Program.FindField(TEXT("spawnflags"),Flags) || !Program.FindField(TEXT("targetname"),Name)) return true;
    auto Word=[&](int32 E,const FQuakeCDefinition& Field,uint32& Value) { return Host.ReadEntityField(E,Field.Offset,1,&Value,Error); };
    auto Number=[&](int32 E,const FQuakeCDefinition& Field,float& Value) {
        uint32 W=0; if (!Word(E,Field,W)) return false; FMemory::Memcpy(&Value,&W,sizeof(Value)); return true; };
    auto Vector=[&](int32 E,const FQuakeCDefinition& Field,FVector& Value) {
        uint32 W[3]; float V[3]; if (!Host.ReadEntityField(E,Field.Offset,3,W,Error)) return false;
        FMemory::Memcpy(V,W,sizeof(V)); Value=FVector(V[0],V[1],V[2]); return !Value.ContainsNaN(); };
    auto Text=[&](int32 E,const FQuakeCDefinition& Field,FString& Value) {
        uint32 W=0; if (!Word(E,Field,W)) return false; Value=W<=MAX_int32 ? Server.GetRuntime().GetString(static_cast<int32>(W)) : FString(); return true; };
    auto IsFunction=[&](uint32 W,const TCHAR* FunctionName) { const int32 F=Program.FindFunction(FunctionName); return F>0 && W==static_cast<uint32>(F); };
    FString ClassName; float Solidity=0;
    if (!Text(Entity,Class,ClassName) || !Number(Entity,Solid,Solidity)) return false;
    if (!QuakeBotDevices::IsDoor(ClassName) || Solidity!=4.f) return true;
    // A linked door's owner is its group's master, which holds the field.
    uint32 OwnerWord=0; if (!Word(Entity,Owner,OwnerWord)) return false;
    int32 Master=Entity;
    if (OwnerWord>static_cast<uint32>(Server.GetMaxClients()) && OwnerWord<static_cast<uint32>(Host.GetEntityCount()) && Host.IsAlive(static_cast<int32>(OwnerWord)))
    {
        FString OwnerClass; if (!Text(static_cast<int32>(OwnerWord),Class,OwnerClass)) return false;
        if (QuakeBotDevices::IsDoor(OwnerClass)) Master=static_cast<int32>(OwnerWord);
    }
    // START_OPEN and TOGGLE reverse or hold what a touch does.
    float MasterFlags=0; if (!Number(Master,Flags,MasterFlags)) return false;
    if (!FMath::IsFinite(MasterFlags) || (static_cast<int32>(MasterFlags)&(1|32))) return true;
    FVector Low,High,At,Open;
    if (!Vector(Entity,Min,Low) || !Vector(Entity,Max,High) || !Vector(Entity,Origin,At) || !Vector(Entity,Pos2,Open)) return false;
    const FBox Bounds(Low,High);
    uint32 FieldWord=0; if (!Word(Master,FieldRef,FieldWord)) return false;
    if (FieldWord>static_cast<uint32>(Server.GetMaxClients()) && FieldWord<static_cast<uint32>(Host.GetEntityCount()) && Host.IsAlive(static_cast<int32>(FieldWord)))
    {
        const int32 Field=static_cast<int32>(FieldWord); uint32 FieldTouch=0,FieldOwner=0; float FieldSolid=0; FVector FieldLow,FieldHigh;
        if (!Word(Field,Touch,FieldTouch) || !Word(Field,Owner,FieldOwner) || !Number(Field,Solid,FieldSolid) ||
            !Vector(Field,Min,FieldLow) || !Vector(Field,Max,FieldHigh)) return false;
        if (FieldSolid!=1.f || FieldOwner!=static_cast<uint32>(Master) || !IsFunction(FieldTouch,TEXT("door_trigger_touch"))) return true;
        Out.Field=FBox(FieldLow,FieldHigh);
    }
    else
    {
        // Navigation is screened as a map spawns, before LinkDoors has
        // run. It gives a group a field unless its master has a name, a
        // key or health, or is marked DONT_LINK; judge this door by that.
        uint32 ThinkWord=0; float When=0,Life=0,Keys=0; FString TargetName;
        if (!Word(Master,Think,ThinkWord) || !Number(Master,NextThink,When) || !Number(Master,Health,Life) ||
            !Number(Master,Items,Keys) || !Text(Master,Name,TargetName)) return false;
        if (!IsFunction(ThinkWord,TEXT("LinkDoors")) || When<=0.f || Life!=0.f || Keys!=0.f || !TargetName.IsEmpty() ||
            (static_cast<int32>(MasterFlags)&4)) return true;
        Out.Field=FBox(Low-FVector(60,60,8),High+FVector(60,60,8));
    }
    Out.Entity=Entity; Out.Generation=Host.GetEntityGeneration(Entity);
    Out.Bounds=Bounds; Out.OpenBounds=Bounds.ShiftBy(Open-At);
    bAutomatic=true; return true;
}

bool FQuakeBotNavigation::CaptureAutomaticDoors(FQuakeCServer& Server,TArray<FAutomaticDoor>& Out,FString& Error)
{
    Out.Reset(); auto& Host=Server.GetHost();
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        FAutomaticDoor Door; bool bAutomatic=false;
        if (!InspectAutomaticDoor(Server,Entity,Door,bAutomatic,Error)) return false;
        if (bAutomatic) Out.Add(Door);
    }
    return true;
}

bool FQuakeBotNavigation::IsOpeningDoorCurrent(FQuakeCServer& Server,const FOpeningDoor& Door)
{
    FAutomaticDoor Current; bool bAutomatic=false; FString Ignored;
    return Server.GetHost().IsAlive(Door.Entity) && Server.GetHost().GetEntityGeneration(Door.Entity)==Door.Generation &&
        InspectAutomaticDoor(Server,Door.Entity,Current,bAutomatic,Ignored) && bAutomatic;
}

bool FQuakeBotNavigation::IsKnownBrushUnchanged(FQuakeCServer& Server,const FKnownBrush& Brush)
{
    auto& Host=Server.GetHost(); FBox Current(ForceInit); bool bKnown=false; FString Ignored;
    if (Brush.Entity<=Server.GetMaxClients() || !Host.IsAlive(Brush.Entity) || Host.GetEntityGeneration(Brush.Entity)!=Brush.Generation ||
        !InspectKnownBrush(Server,Brush.Entity,Current,bKnown,Ignored)) return false;
    return bKnown && Current.Min.Equals(Brush.Bounds.Min,.125) && Current.Max.Equals(Brush.Bounds.Max,.125);
}

bool FQuakeBotNavigation::IsDoorOpenedOnTheWay(const FVector& From,const FVector& To,const FBox& Door,TConstArrayView<FDoorOpener> Openers)
{
    const FVector Mins(-16,-16,-24),Maxs(16,16,32),Height(0,0,24),A=From+Height,B=To+Height;
    // Test the centre line against a box grown by the hull. Limit the trigger
    // test to the part of the walk before the hull first meets the door.
    auto Intersects=[&](const FBox& Box,double End,double& Enter) {
        Enter=0.0; double Leave=End; const FBox Reach(Box.Min-Maxs,Box.Max-Mins);
        for (int32 Axis=0; Axis<3 && Enter<=Leave; ++Axis)
        {
            const double Delta=B[Axis]-A[Axis];
            if (FMath::Abs(Delta)<1e-6) { if (A[Axis]<Reach.Min[Axis] || A[Axis]>Reach.Max[Axis]) return false; continue; }
            double T0=(Reach.Min[Axis]-A[Axis])/Delta,T1=(Reach.Max[Axis]-A[Axis])/Delta;
            if (T0>T1) Swap(T0,T1);
            Enter=FMath::Max(Enter,T0); Leave=FMath::Min(Leave,T1);
        }
        return Enter<=Leave;
    };
    double DoorEnter=0.0;
    if (!Intersects(Door,1.0,DoorEnter)) return true;
    // multi_touch fires only for a player not facing against the trigger's
    // movedir; a walker faces the way it walks.
    const FVector Facing=(B-A).GetSafeNormal2D();
    return Openers.ContainsByPredicate([&](const FDoorOpener& Opener) {
        double TriggerEnter=0.0;
        return Intersects(Opener.Bounds,DoorEnter,TriggerEnter) &&
            (Opener.MoveDir.IsNearlyZero() || FVector::DotProduct(Facing,Opener.MoveDir)>=0.0); });
}

FString FQuakeBotNavigation::GetNavigationDirectory()
{
    FString Directory;
    GConfig->GetString(TEXT("/Script/Quake.QuakeTestData"),TEXT("NavigationDirectory"),Directory,GGameIni);
    const FString Environment=FPlatformMisc::GetEnvironmentVariable(TEXT("QUAKE_NAV_DIR"));
    if (!Environment.IsEmpty()) Directory=Environment;
    FParse::Value(FCommandLine::Get(),TEXT("QuakeNavDirectory="),Directory);
    return Directory;
}

bool FQuakeBotNavigation::FindNavigationData(const FString& MapName,TArray<uint8>& Bytes,FString* OutSource)
{
    const FString Entry=TEXT("bots/navigation/")+MapName.ToLower().Replace(TEXT(":"),TEXT("/"))+TEXT(".nav");	// q2:q2dm1's is q2/q2dm1.nav
    auto From=[&](const FString& Directory,const TCHAR* Source) {
        if (Directory.IsEmpty() || !FQuakePak::ReadEntry(Directory,Entry,Bytes)) return false;
        if (OutSource) *OutSource=Source;
        return true;
    };
    // An explicit navigation directory replaces any other copy of a map's
    // file; the game's own layers come next, a mod's over the base game's.
    if (From(GetNavigationDirectory(),TEXT("override"))) return true;
    if (FQuakePak::ReadEntryFromLayers(FQuakePak::GetDataDirectory(),FQuakePak::GetModDirectory(),Entry,Bytes))
    { if (OutSource) *OutSource=TEXT("game"); return true; }
    // The original data has none; the rerelease, installed beside it, does.
    if (FQuakePak::ReadRereleaseEntry(Entry,Bytes)) { if (OutSource) *OutSource=TEXT("rerelease"); return true; }
    const FString Bundled=FQuakePak::GetBundledDataDirectory();
    if (!FPaths::IsSamePath(Bundled,FQuakePak::GetDataDirectory()) && From(Bundled,TEXT("bundled"))) return true;
    // Older setups name only the remaster's music folder, beside its bots folder.
    FString Music;
    if (GConfig->GetString(TEXT("/Script/Quake.QuakeTestData"),TEXT("MusicDirectory"),Music,GGameIni) && !Music.IsEmpty())
    { FPaths::NormalizeDirectoryName(Music); if (From(FPaths::GetPath(Music),TEXT("music folder"))) return true; }
    return false;
}

bool FQuakeBotNavigation::LoadForMap(const FString& MapName, const FQuakeCHullTrace& Trace, FWorldFit& Fit, FString& Error,FQuakeCServer* Server)
{
    Error.Reset();
    if (MapName.IsEmpty() || MapName.Len()>128)
    { Error=TEXT("Invalid navigation map name"); return false; }
    for (TCHAR C : MapName)
        if (!((C>=TEXT('a') && C<=TEXT('z')) || (C>=TEXT('A') && C<=TEXT('Z')) ||
            (C>=TEXT('0') && C<=TEXT('9')) || C==TEXT('_') || C==TEXT('-') || C==TEXT(':')))
        { Error=TEXT("Invalid navigation map name"); return false; }
    TArray<uint8> Bytes; FString Source;
    if (!FindNavigationData(MapName,Bytes,&Source)) { Error=FString::Printf(TEXT("No navigation data for %s"),*MapName); return false; }
    FQuakeBotNavigation Candidate; FWorldFit CandidateFit;
    // First judge the raw file on static sweeps alone: the predictions that
    // need the live server run once, after the repairs below.
    if (!Candidate.LoadNav(Bytes,Error) || !Candidate.CheckWorldFit(Trace,CandidateFit,Error)) return false;
    if (!CandidateFit.bCompatible)
    { Error=FString::Printf(TEXT("Navigation for %s does not fit this map (%d/%d nodes, %d/%d walk links)"),
        *MapName,CandidateFit.ClearNodes,CandidateFit.Nodes,CandidateFit.ClearWalkLinks,CandidateFit.WalkLinks); return false; }
    // Preserve the raw map-fit rejection above. Only then repair nodes a few
    // units below a floor or into a wall, and rescreen every edge against the
    // adjusted graph.
    int32 Raised=0; TArray<int32> Repaired; TArray<FVector> FileOrigins;
    for (const FNode& Node : Candidate.Nodes) FileOrigins.Add(Node.Origin);
    if (Server && !Candidate.RepairEmbeddedNodes(Trace,*Server,Repaired,Raised,Error)) return false;
    if (Server && !Candidate.CheckWorldFit(Trace,CandidateFit,Error,Server)) return false;
    if (!CandidateFit.bCompatible) { Error=TEXT("Adjusted navigation does not fit the map"); return false; }
    CandidateFit.RaisedNodes=Raised;
    for (int32 Node : Repaired) CandidateFit.RepairedFrom.Add(FileOrigins[Node]);
    CandidateFit.RepairedNodes=MoveTemp(Repaired);
    UE_LOG(LogTemp,Display,TEXT("Bot navigation for %s: the %s's .nav file"),*MapName,*Source);
    *this=MoveTemp(Candidate); Fit=MoveTemp(CandidateFit); return true;
}

bool FQuakeBotNavigation::RepairEmbeddedNodes(const FQuakeCHullTrace& Trace,FQuakeCServer& Server,TArray<int32>& OutRepaired,int32& OutRaised,FString& Error)
{
    OutRepaired.Reset(); OutRaised=0; const FVector Height(0,0,24),Mins(-16,-16,-24),Maxs(16,16,32);
    // Judge triggers here the same way the walk screens do. A node standing
    // where a door opener or a secret trigger overlaps it is not standing
    // anywhere dangerous, and refusing to repair it left the node unfit for
    // good: one such node on E3M6 held 34 items out of reach.
    TSet<int32> SafeTriggers;
    if (!FQuakeBotButtons::CaptureSafeWalkingTriggers(Server,SafeTriggers,Error)) return false;
    // A teleporter's entry node stands in its trigger on purpose: the trigger
    // is the device the node's teleport link uses. Refusing to repair one
    // for standing by a trigger left DM6's lower corridor with no way out,
    // where a bot that fell in ran between three nodes for ninety seconds.
    TSet<int32> TeleportTriggers(SafeTriggers);
    {
        auto& Host=Server.GetHost(); FQuakeCDefinition Class;
        if (Server.GetProgram().FindField(TEXT("classname"),Class))
            for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
            {
                uint32 Word=0;
                if (!Host.IsAlive(Entity) || !Host.ReadEntityField(Entity,Class.Offset,1,&Word,Error)) continue;
                if (Word<=MAX_int32 && Server.GetRuntime().GetString(static_cast<int32>(Word))==TEXT("trigger_teleport")) TeleportTriggers.Add(Entity);
            }
    }
    bool bTeleportEntry=false;
    // Accept a repaired hull position resting on dry, walkable floor away from triggers.
    auto Settle=[&](const FVector& Position,double Below,FVector& Out,bool& bSettled) {
        bSettled=false; FQuakeCTraceResult Floor;
        if (!Trace.TraceWorldHull(Position,Position-FVector(0,0,Below),Mins,Maxs,Floor,Error)) return false;
        if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1.f || Floor.PlaneNormal.Z<.7) return true;
        int32 Contents=0; bool bTrigger=false;
        if (!Trace.PointContents(Floor.EndPosition-FVector(0,0,22),Contents,Error) ||
            !FQuakeBotWalkProbe::HasNearbyTrigger(Server,Floor.EndPosition,Floor.EndPosition,bTrigger,Error,true,
                bTeleportEntry ? &TeleportTriggers : &SafeTriggers)) return false;
        if (Contents!=-1 || bTrigger) return true;
        Out=Floor.EndPosition; bSettled=true; return true;
    };
    auto Fits=[&](const FVector& Position,bool& bFits) {
        FQuakeCTraceResult Hit; if (!Trace.TraceWorldHull(Position,Position,Mins,Maxs,Hit,Error)) return false;
        bFits=!Hit.bStartSolid && !Hit.bAllSolid; return true;
    };
    for (int32 Index=0; Index<Nodes.Num(); ++Index)
    {
        FNode& Node=Nodes[Index];
        bTeleportEntry=false;
        for (int32 I=0; I<Node.LinkCount; ++I)
            if (Links.IsValidIndex(Node.FirstLink+I) && Links[Node.FirstLink+I].Type==2) bTeleportEntry=true;
        const FVector Original=Node.Origin+Height; bool bFits=false;
        if (!Fits(Original,bFits)) return false;
        if (bFits) continue;
        // Slightly below the floor: raise it at most eight units onto that floor.
        bool bRepaired=false;
        for (double Raise : {2.0,4.0,6.0,8.0})
        {
            const FVector Above=Original+FVector(0,0,Raise); FVector Settled;
            if (!Fits(Above,bFits)) return false;
            if (!bFits) continue;
            bool bSettled=false; if (!Settle(Above,Raise+2.0,Settled,bSettled)) return false;
            if (!bSettled || Settled.Z<=Original.Z+.25 || Settled.Z>Original.Z+8.0) continue;
            Node.Origin=Settled-Height; ++OutRaised; bRepaired=true; break;
        }
        if (bRepaired) { OutRepaired.Add(Index); continue; }
        // On the floor but closer to a wall than our map's hulls allow: move it
        // sideways at most 16 units to the nearest spot where the hull fits,
        // on floor no more than eight units lower, and only along a line that
        // keeps the hull's centre in the open, so it cannot cross a wall.
        int32 Contents=0; if (!Trace.PointContents(Original,Contents,Error)) return false;
        if (Contents!=-1) continue;
        for (int32 Radius=1; Radius<=16 && !bRepaired; ++Radius)
            for (int32 Step=0; Step<16 && !bRepaired; ++Step)
            {
                const double Angle=Step*PI/8.0;
                const FVector Side=Original+FVector(FMath::Cos(Angle)*Radius,FMath::Sin(Angle)*Radius,0);
                if (!Fits(Side,bFits)) return false;
                if (!bFits) continue;
                FQuakeCTraceResult Line;
                if (!Trace.TraceWorldHull(Original,Side,FVector::ZeroVector,FVector::ZeroVector,Line,Error)) return false;
                if (Line.bStartSolid || Line.bAllSolid || Line.Fraction<1.f) continue;
                FVector Settled; bool bSettled=false; if (!Settle(Side,8.0,Settled,bSettled)) return false;
                if (!bSettled) continue;
                Node.Origin=Settled-Height; bRepaired=true;
            }
        if (bRepaired) OutRepaired.Add(Index);
    }
    return true;
}

bool FQuakeBotNavigation::LoadGenerated(const FQuakeBotGeneratedNav::FResult& Generated,FString& Error,FWorldFit* OutFit)
{
    Error.Reset();
    if (Generated.bCanceled || !Generated.Error.IsEmpty() || Generated.Nodes.IsEmpty() || Generated.Nodes.Num()>4096)
    { Error=TEXT("Generated navigation is unavailable or invalid"); return false; }
    FQuakeBotNavigation Candidate; FWorldFit Fit; TArray<TPair<int32,const FQuakeBotGeneratedNav::FJump*>> Jumps;
    Candidate.Nodes.Reserve(Generated.Nodes.Num());
    auto ValidBox=[](const FBox& Box) { return Box.IsValid && !Box.Min.ContainsNaN() && !Box.Max.ContainsNaN() &&
        Box.Min.GetAbsMax()<=1000100.0 && Box.Max.GetAbsMax()<=1000100.0 &&
        Box.Min.X<=Box.Max.X && Box.Min.Y<=Box.Max.Y && Box.Min.Z<=Box.Max.Z; };
    if (Generated.Supports.Num()>128) { Error=TEXT("Too many generated navigation supports"); return false; }
    TSet<int32> SupportEntities;
    for (const auto& Support : Generated.Supports)
    {
        if (Support.Entity<=0 || Support.Generation==0 || Support.ModelIndex<=0 || !ValidBox(Support.Bounds) ||
            Support.Origin.ContainsNaN() || Support.Origin.GetAbsMax()>1000000.0 || SupportEntities.Contains(Support.Entity))
        { Error=TEXT("Invalid generated navigation support"); return false; }
        SupportEntities.Add(Support.Entity);
    }
    Fit.WalkSupports=Generated.Supports;
    for (const auto& Pad : Generated.Pads)
    {
        if (!ValidBox(Pad.Bounds) || Pad.Velocity.ContainsNaN() || Pad.Aim.ContainsNaN() || Pad.Aim.GetAbsMax()>1000000.0 || !(Pad.Gravity>0.0))
        { Error=TEXT("Invalid generated jump pad"); return false; }
        Candidate.Pads.Add(Pad);
    }
    for (int32 Index=0; Index<Generated.Nodes.Num(); ++Index)
    {
        const auto& Source=Generated.Nodes[Index];
        if (Source.Origin.ContainsNaN() || Source.Origin.GetAbsMax()>1000000.0 ||
            int64(Source.Links.Num())+Source.TeleportLinks.Num()+Source.PlatformLinks.Num()+Source.Jumps.Num()>65535 ||
            int64(Candidate.Links.Num())+Source.Links.Num()+Source.TeleportLinks.Num()+Source.PlatformLinks.Num()+Source.Jumps.Num()>65535 ||
            (!Source.LinkSupports.IsEmpty() && Source.LinkSupports.Num()!=Source.Links.Num()) ||
            (!Source.TeleportPads.IsEmpty() && Source.TeleportPads.Num()!=Source.TeleportLinks.Num()) ||
            (OutFit && (Source.LinkBounds.Num()!=Source.Links.Num() || Source.TeleportBounds.Num()!=Source.TeleportLinks.Num() ||
                Source.TeleportTriggers.Num()!=Source.TeleportLinks.Num() || Source.TeleportDestinations.Num()!=Source.TeleportLinks.Num())))
        { Error=TEXT("Invalid generated navigation node or link count"); return false; }
        FNode Node; Node.Origin=Source.Origin-FVector(0,0,24); Node.FirstLink=Candidate.Links.Num();
        Node.LinkCount=Source.Links.Num()+Source.TeleportLinks.Num()+Source.PlatformLinks.Num()+Source.Jumps.Num();
        Fit.WalkLinks+=Source.Links.Num();
        TSet<int32> Seen;
        for (int32 LinkIndex=0; LinkIndex<Source.Links.Num(); ++LinkIndex)
        {
            const int32 Target=Source.Links[LinkIndex];
            const int32 Support=Source.LinkSupports.IsEmpty() ? INDEX_NONE : Source.LinkSupports[LinkIndex];
            if (Support!=INDEX_NONE && !Generated.Supports.IsValidIndex(Support))
            { Error=TEXT("Invalid generated walk support reference"); return false; }
            if (!Generated.Nodes.IsValidIndex(Target) || Target==Index || Seen.Contains(Target))
            { Error=TEXT("Invalid generated navigation link"); return false; }
            if (OutFit)
            {
                const FBox& Bounds=Source.LinkBounds[LinkIndex];
                if (!Bounds.IsValid || Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN() ||
                    Bounds.Min.GetAbsMax()>1000100.0 || Bounds.Max.GetAbsMax()>1000100.0 ||
                    Bounds.Min.X>Bounds.Max.X || Bounds.Min.Y>Bounds.Max.Y || Bounds.Min.Z>Bounds.Max.Z ||
                    !Bounds.IsInsideOrOn(Source.Origin) || !Bounds.IsInsideOrOn(Generated.Nodes[Target].Origin))
                { Error=TEXT("Invalid generated navigation path bounds"); return false; }
                Fit.SimulatedWalkBounds.Add(Bounds);
                Fit.GeneratedWalk.Add(1); Fit.TolerantWalkCandidate.Add(4);
                Fit.RequiredWalkSupport.Add(Support);
                Fit.GeneratedTeleportTriggers.Add(FBox(ForceInit)); Fit.GeneratedTeleportDestinations.Add(FVector::ZeroVector);
                Fit.GeneratedPlatforms.AddDefaulted();
            }
            Seen.Add(Target); FLink Link; Link.Target=Target; Link.Type=0; Candidate.Links.Add(Link);
        }
        for (int32 LinkIndex=0; LinkIndex<Source.TeleportLinks.Num(); ++LinkIndex)
        {
            const int32 Target=Source.TeleportLinks[LinkIndex];
            if (!Generated.Nodes.IsValidIndex(Target) || Target==Index || Seen.Contains(Target))
            { Error=TEXT("Invalid generated teleport link"); return false; }
            if (OutFit)
            {
                const FBox& Bounds=Source.TeleportBounds[LinkIndex];
                const FBox& Trigger=Source.TeleportTriggers[LinkIndex]; const FVector Destination=Source.TeleportDestinations[LinkIndex];
                if (!Bounds.IsValid || Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN() ||
                    Bounds.Min.GetAbsMax()>1000100.0 || Bounds.Max.GetAbsMax()>1000100.0 ||
                    Bounds.Min.X>Bounds.Max.X || Bounds.Min.Y>Bounds.Max.Y || Bounds.Min.Z>Bounds.Max.Z ||
                    !Bounds.IsInsideOrOn(Source.Origin) || !Trigger.IsValid || Trigger.Min.ContainsNaN() || Trigger.Max.ContainsNaN() ||
                    Trigger.Min.GetAbsMax()>1000000.0 || Trigger.Max.GetAbsMax()>1000000.0 ||
                    Trigger.Min.X>Trigger.Max.X || Trigger.Min.Y>Trigger.Max.Y || Trigger.Min.Z>Trigger.Max.Z ||
                    Destination.ContainsNaN() || Destination.GetAbsMax()>1000000.0)
                { Error=TEXT("Invalid generated teleport approach bounds"); return false; }
                Fit.SimulatedWalkBounds.Add(Bounds); Fit.GeneratedWalk.Add(0); Fit.TolerantWalkCandidate.Add(0);
                Fit.RequiredWalkSupport.Add(INDEX_NONE);
                Fit.GeneratedTeleportTriggers.Add(Trigger); Fit.GeneratedTeleportDestinations.Add(Destination);
                Fit.GeneratedPlatforms.AddDefaulted();
            }
            const int32 Pad=Source.TeleportPads.IsEmpty() ? INDEX_NONE : Source.TeleportPads[LinkIndex];
            if (Pad!=INDEX_NONE)
            {
                if (!Candidate.Pads.IsValidIndex(Pad)) { Error=TEXT("Invalid generated jump-pad link"); return false; }
                Candidate.PadLinks.Add({Candidate.Links.Num(),Pad,Source.TeleportDestinations[LinkIndex]});
            }
            Seen.Add(Target); FLink Link; Link.Target=Target; Link.Type=2; Candidate.Links.Add(Link);
        }
        for (const auto& SourceLink : Source.PlatformLinks)
        {
            const int32 Target=SourceLink.Target; const auto& Platform=SourceLink.Platform;
            if (!Generated.Nodes.IsValidIndex(Target) || Target==Index || Seen.Contains(Target) || Candidate.Traversals.Num()>=65535 ||
                Platform.Brush.Entity<=0 || Platform.Brush.Generation==0 || Platform.Brush.ModelIndex<=0 || Platform.Trigger<=0 ||
                Platform.TriggerGeneration==0 || !ValidBox(Platform.Brush.Bounds) || !ValidBox(Platform.TriggerBounds) ||
                !ValidBox(SourceLink.ApproachBounds) || !ValidBox(SourceLink.ExitBounds) || !ValidBox(SourceLink.RideBounds) ||
                Platform.Brush.Origin.ContainsNaN() || Platform.BottomOrigin.ContainsNaN() || Platform.TopOrigin.ContainsNaN() ||
                Platform.Brush.Origin.GetAbsMax()>1000000.0 || Platform.BottomOrigin.GetAbsMax()>1000000.0 || Platform.TopOrigin.GetAbsMax()>1000000.0 ||
                FMath::Abs(Platform.TopOrigin.X-Platform.BottomOrigin.X)>.01 || FMath::Abs(Platform.TopOrigin.Y-Platform.BottomOrigin.Y)>.01 ||
                FMath::Abs(Platform.Brush.Origin.X-Platform.BottomOrigin.X)>.01 || FMath::Abs(Platform.Brush.Origin.Y-Platform.BottomOrigin.Y)>.01 ||
                Platform.TopOrigin.Z<=Platform.BottomOrigin.Z || Platform.TopOrigin.Z-Platform.BottomOrigin.Z>FQuakeBotGeneratedNav::MaxPlatformTravel ||
                SourceLink.Board.ContainsNaN() || SourceLink.Exit.ContainsNaN() || SourceLink.Board.GetAbsMax()>1000000.0 ||
                SourceLink.Exit.GetAbsMax()>1000000.0 || !SourceLink.ApproachBounds.IsInsideOrOn(Source.Origin) ||
                !SourceLink.ApproachBounds.IsInsideOrOn(SourceLink.Board) || !SourceLink.ExitBounds.IsInsideOrOn(SourceLink.Exit) ||
                !SourceLink.ExitBounds.IsInsideOrOn(Generated.Nodes[Target].Origin) || !SourceLink.RideBounds.IsInsideOrOn(SourceLink.Board) ||
                !SourceLink.RideBounds.IsInsideOrOn(SourceLink.Exit) || SourceLink.Exit.Z<=SourceLink.Board.Z ||
                FVector::DistSquared2D(Source.Origin,SourceLink.Board)>192.0*192.0 ||
                FVector::DistSquared2D(Generated.Nodes[Target].Origin,SourceLink.Exit)>192.0*192.0)
            { Error=TEXT("Invalid generated platform link"); return false; }
            const FVector Center=Platform.Brush.Bounds.GetCenter();
            const FVector ExpectedBoard(Center.X,Center.Y,Platform.Brush.Bounds.Max.Z+Platform.BottomOrigin.Z-Platform.Brush.Origin.Z+23.0);
            const FVector ExpectedExit(Center.X,Center.Y,Platform.Brush.Bounds.Max.Z+Platform.TopOrigin.Z-Platform.Brush.Origin.Z+23.0);
            if (!SourceLink.Board.Equals(ExpectedBoard,.125) || !SourceLink.Exit.Equals(ExpectedExit,.125))
            { Error=TEXT("Generated platform link does not match its brush endpoints"); return false; }
            FTraversal Traversal; Traversal.Points[0]=Source.Origin-FVector(0,0,24);
            Traversal.Points[1]=SourceLink.Board-FVector(0,0,24); Traversal.Points[2]=SourceLink.Exit-FVector(0,0,24);
            FLink Link; Link.Target=Target; Link.Type=6; Link.Traversal=Candidate.Traversals.Add(Traversal);
            FEntityLink Binding; Binding.Link=Candidate.Links.Num(); Binding.Entity=Platform.Brush.Entity;
            Binding.EntityGeneration=Platform.Brush.Generation; Binding.Trigger=Platform.Trigger; Binding.TriggerGeneration=Platform.TriggerGeneration;
            Binding.ModelIndex=Platform.Brush.ModelIndex; Binding.Mins=Platform.Brush.Bounds.Min; Binding.Maxs=Platform.Brush.Bounds.Max;
            Binding.TriggerBounds=Platform.TriggerBounds;
            Candidate.EntityLinks.Add(Binding); Candidate.Links.Add(Link); Seen.Add(Target);
            if (OutFit)
            {
                Fit.SimulatedWalkBounds.Add(FBox(ForceInit)); Fit.GeneratedWalk.Add(0); Fit.TolerantWalkCandidate.Add(0);
                Fit.RequiredWalkSupport.Add(INDEX_NONE);
                Fit.GeneratedTeleportTriggers.Add(FBox(ForceInit)); Fit.GeneratedTeleportDestinations.Add(FVector::ZeroVector);
                FGeneratedPlatformSafety Safety; Safety.Approach=SourceLink.ApproachBounds; Safety.Exit=SourceLink.ExitBounds;
                Safety.Ride=SourceLink.RideBounds; Safety.Trigger=Platform.TriggerBounds; Fit.GeneratedPlatforms.Add(MoveTemp(Safety));
            }
        }
        for (const auto& Jump : Source.Jumps)
        {
            if (!Generated.Nodes.IsValidIndex(Jump.Target) || Jump.Target==Index || Seen.Contains(Jump.Target) || Candidate.Traversals.Num()>=65535 ||
                Jump.Runup.ContainsNaN() || Jump.Takeoff.ContainsNaN() || Jump.Step.ContainsNaN() || !ValidBox(Jump.Bounds) || !Jump.Bounds.IsInsideOrOn(Source.Origin) ||
                !Jump.Bounds.IsInsideOrOn(Jump.Runup) || !Jump.Bounds.IsInsideOrOn(Generated.Nodes[Jump.Target].Origin))
            { Error=TEXT("Invalid generated jump link"); return false; }
            FTraversal Traversal; Traversal.Points[0]=Jump.Runup-FVector(0,0,24);
            Traversal.Points[1]=Jump.Takeoff-FVector(0,0,24); Traversal.Points[2]=Generated.Nodes[Jump.Target].Origin-FVector(0,0,24);
            FLink Link; Link.Target=Jump.Target; Link.Type=1; Link.Traversal=Candidate.Traversals.Add(Traversal);
            Jumps.Emplace(Candidate.Links.Num(),&Jump); Candidate.Links.Add(Link); Seen.Add(Jump.Target);
            if (OutFit)
            {
                Fit.SimulatedWalkBounds.Add(Jump.Bounds); Fit.GeneratedWalk.Add(0); Fit.TolerantWalkCandidate.Add(0);
                Fit.RequiredWalkSupport.Add(INDEX_NONE); Fit.GeneratedPlatforms.AddDefaulted();
                Fit.GeneratedTeleportTriggers.Add(FBox(ForceInit)); Fit.GeneratedTeleportDestinations.Add(FVector::ZeroVector);
            }
        }
        Candidate.Nodes.Add(Node);
    }
    if (OutFit)
    {
        if (Fit.WalkLinks==0) { Error=TEXT("Generated navigation has no walk links"); return false; }
        const int32 NodeCount=Candidate.Nodes.Num(),LinkCount=Candidate.Links.Num();
        Fit.Nodes=Fit.ClearNodes=NodeCount; Fit.bCompatible=true; Fit.bGenerated=true;
        Fit.NodeClear.Init(1,NodeCount); Fit.WalkLinkClear.Init(0,LinkCount);
        Fit.DropLinkCandidate.Init(0,LinkCount); Fit.JumpLinkCandidate.Init(0,LinkCount);
        Fit.SimulatedJumps.SetNum(LinkCount); Fit.SimulatedBrushes.SetNum(LinkCount); Fit.SecretDoors.SetNum(LinkCount); Fit.HarmfulLiquid.Init(0,LinkCount);
        Fit.ClosedDoorWalks.Init(0,LinkCount); Fit.TrapLinks.Init(0,LinkCount);
        for (const auto& Jump : Jumps)
        { Fit.JumpLinkCandidate[Jump.Key]=2; Fit.SimulatedJumps[Jump.Key]={Jump.Value->Runup,Jump.Value->Takeoff,Jump.Value->bDouble,Jump.Value->Step}; }
    }
    *this=MoveTemp(Candidate); if (OutFit) *OutFit=MoveTemp(Fit); return true;
}

bool FQuakeBotNavigation::LoadNav(TConstArrayView<uint8> Bytes, FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotLoadNavigation);
    Error.Reset(); FReader Reader{Bytes}; uint32 Magic=0, Format=0, NodeCount=0, LinkCount=0, TraversalCount=0;
    if (!Reader.U32(Magic) || Magic!=0x3256414e || !Reader.U32(Format) || Format<9 || Format>17 ||
        !Reader.U32(NodeCount) || !Reader.U32(LinkCount) || !Reader.U32(TraversalCount) ||
        NodeCount>65535 || LinkCount>65535 || TraversalCount>65535)
    { Error=TEXT("Invalid or unsupported NAV2 header"); return false; }
    if (Format>=16) { float Extra=0; if (!Reader.Float(Extra)) { Error=TEXT("Invalid NAV2 header value"); return false; } }
    const int64 Required=int64(NodeCount)*20+int64(LinkCount)*6+int64(TraversalCount)*36;
    if (Required>Bytes.Num()-Reader.Offset) { Error=TEXT("Truncated NAV2 graph"); return false; }
    FQuakeBotNavigation Result; Result.Version=static_cast<int32>(Format);
    Result.Nodes.SetNum(NodeCount); Result.Links.SetNum(LinkCount); Result.Traversals.SetNum(TraversalCount);
    uint32 NextLink=0;
    for (FNode& Node : Result.Nodes)
    {
        uint16 Flags=0, Count=0, First=0, Radius=0;
        if (!Reader.U16(Flags)||!Reader.U16(Count)||!Reader.U16(First)||!Reader.U16(Radius) || First!=NextLink || uint32(First)+Count>LinkCount)
        { Error=TEXT("Invalid NAV2 node links"); return false; }
        NextLink+=Count;
        Node.Flags=Flags; Node.LinkCount=Count; Node.FirstLink=First; Node.Radius=Radius;
    }
    if (NextLink!=LinkCount) { Error=TEXT("NAV2 links are not owned by nodes"); return false; }
    for (FNode& Node : Result.Nodes) if (!Reader.Vector(Node.Origin)) { Error=TEXT("Invalid NAV2 node origin"); return false; }
    for (FLink& Link : Result.Links)
    {
        uint16 Target=0, Type=0, Traversal=0;
        if (!Reader.U16(Target)||!Reader.U16(Type)||!Reader.U16(Traversal) || Target>=NodeCount ||
            (Traversal!=MAX_uint16 && Traversal>=TraversalCount))
        { Error=TEXT("Invalid NAV2 link"); return false; }
        Link.Target=Target; Link.Type=Type; Link.Traversal=Traversal==MAX_uint16 ? INDEX_NONE : Traversal;
    }
    for (FTraversal& Traversal : Result.Traversals)
        for (FVector& Point : Traversal.Points) if (!Reader.Vector(Point)) { Error=TEXT("Invalid NAV2 traversal"); return false; }
    if (Format>=15)
    {
        uint32 Count=0;
        if (!Reader.U32(Count) || int64(Count)*30!=Bytes.Num()-Reader.Offset)
        { Error=TEXT("Invalid NAV2 entity-link table"); return false; }
        Result.EntityLinks.Reserve(Count);
        for (uint32 I=0; I<Count; ++I)
        {
            uint16 Link=0; uint32 Entity=0; FEntityLink Entry;
            if (!Reader.U16(Link) || Link>=LinkCount || !Reader.Vector(Entry.Mins) || !Reader.Vector(Entry.Maxs) || !Reader.U32(Entity) ||
                Entry.Mins.X>Entry.Maxs.X || Entry.Mins.Y>Entry.Maxs.Y || Entry.Mins.Z>Entry.Maxs.Z)
            { Error=TEXT("Invalid NAV2 entity link"); return false; }
            Entry.Link=Link; FMemory::Memcpy(&Entry.Entity,&Entity,4); Result.EntityLinks.Add(Entry);
        }
    }
    // Earlier versions have several incompatible trailing sections; they are
    // deliberately ignored rather than interpreted as the newer entity table.
    *this=MoveTemp(Result); return true;
}

bool FQuakeBotNavigation::FindPath(int32 Start, int32 Goal, FLinkCost Cost, FPath& Out, FString& Error) const
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotFindPath);
    Error.Reset();
    if (!Nodes.IsValidIndex(Start) || !Nodes.IsValidIndex(Goal)) { Error=TEXT("Invalid navigation endpoint"); return false; }
    struct FQueueItem { double Cost; int32 Node; };
    struct FCompare { bool operator()(const FQueueItem& A,const FQueueItem& B) const { return A.Cost==B.Cost ? A.Node>B.Node : A.Cost>B.Cost; } };
    std::priority_queue<FQueueItem,std::vector<FQueueItem>,FCompare> Open;
    TArray<double> Distance; Distance.Init(TNumericLimits<double>::Max(),Nodes.Num());
    TArray<int32> Parent, ParentLink; Parent.Init(INDEX_NONE,Nodes.Num()); ParentLink.Init(INDEX_NONE,Nodes.Num());
    Distance[Start]=0; Open.push({0,Start});
    while (!Open.empty())
    {
        const FQueueItem Current=Open.top(); Open.pop();
        if (Current.Cost!=Distance[Current.Node]) continue;
        if (Current.Node==Goal) break;
        const FNode& Node=Nodes[Current.Node];
        for (int32 I=0; I<Node.LinkCount; ++I)
        {
            const int32 LinkIndex=Node.FirstLink+I; const FLink& Link=Links[LinkIndex]; double Edge=0;
            if (!Cost(Current.Node,LinkIndex,Link,Edge)) continue;
            const double Next=Current.Cost+Edge;
            if (!FMath::IsFinite(Edge) || Edge<0 || !FMath::IsFinite(Next)) { Error=TEXT("Invalid navigation link cost"); return false; }
            if (Next>=Distance[Link.Target]) continue;
            Distance[Link.Target]=Next; Parent[Link.Target]=Current.Node; ParentLink[Link.Target]=LinkIndex; Open.push({Next,Link.Target});
        }
    }
    if (Distance[Goal]==TNumericLimits<double>::Max()) { Error=TEXT("Navigation goal is unreachable"); return false; }
    FPath Result; Result.Cost=Distance[Goal];
    for (int32 Node=Goal; Node!=Start; Node=Parent[Node]) { Result.Nodes.Add(Node); Result.Links.Add(ParentLink[Node]); }
    Result.Nodes.Add(Start); Algo::Reverse(Result.Nodes); Algo::Reverse(Result.Links); Out=MoveTemp(Result); return true;
}

bool FQuakeBotNavigation::CheckWorldFit(const FQuakeCHullTrace& Trace, FWorldFit& Out, FString& Error,FQuakeCServer* Server) const
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotCheckNavigationWorldFit);
    Error.Reset(); FWorldFit Result; Result.Nodes=Nodes.Num();
    if (Nodes.IsEmpty()) { Error=TEXT("Navigation graph has no nodes"); return false; }
    Result.NodeClear.Init(0,Nodes.Num()); Result.WalkLinkClear.Init(0,Links.Num()); Result.DropLinkCandidate.Init(0,Links.Num());
    Result.TolerantWalkCandidate.Init(0,Links.Num());
    Result.GeneratedWalk.Init(0,Links.Num());
    Result.SimulatedWalkBounds.Init(FBox(ForceInit),Links.Num());
    Result.JumpLinkCandidate.Init(0,Links.Num());
    Result.SimulatedJumps.SetNum(Links.Num());
    Result.SimulatedBrushes.SetNum(Links.Num()); Result.OpeningDoors.SetNum(Links.Num()); Result.TrainLinks.SetNum(Links.Num());
    Result.SecretDoors.SetNum(Links.Num()); Result.HarmfulLiquid.Init(0,Links.Num());
    Result.ClosedDoorWalks.Init(0,Links.Num()); Result.TrapLinks.Init(0,Links.Num());
    const FVector Mins(-16,-16,-24), Maxs(16,16,32), Height(0,0,24);
    // A node can float a few units over its floor. A real bot stands on that
    // floor, so start dry walking predictions there: from the node's height,
    // the predictor's step-up would reach a ledge a bot cannot climb.
    // Which triggers a walk may cross, judged once for the whole screen: the
    // predicate walks a trigger's whole door group, so it cannot be repeated
    // for every trigger on every one of a map's thousand links.
    TSet<int32> SafeTriggers;
    if (Server && !FQuakeBotButtons::CaptureSafeWalkingTriggers(*Server,SafeTriggers,Error)) return false;
    // Walking onto a lift's deck touches the trigger that starts it, which is
    // how a bot boards: the deck's node carries the lift link. Excuse that one
    // trigger for walks that end on the deck, and no other.
    TArray<TPair<int32,FBox>> LiftTriggers;
    if (Server)
    {
        auto& Host=Server->GetHost(); const auto& Program=Server->GetProgram(); FQuakeCDefinition Touch,Min,Max;
        const int32 Center=Program.FindFunction(TEXT("plat_center_touch"));
        if (Center>0 && Program.FindField(TEXT("touch"),Touch) && Program.FindField(TEXT("absmin"),Min) && Program.FindField(TEXT("absmax"),Max))
            for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
            {
                uint32 Word=0,Low[3],High[3]; float L[3],H[3];
                if (!Host.IsAlive(Entity) || !Host.ReadEntityField(Entity,Touch.Offset,1,&Word,Error) || Word!=static_cast<uint32>(Center)) continue;
                if (!Host.ReadEntityField(Entity,Min.Offset,3,Low,Error) || !Host.ReadEntityField(Entity,Max.Offset,3,High,Error)) return false;
                FMemory::Memcpy(L,Low,sizeof(L)); FMemory::Memcpy(H,High,sizeof(H));
                LiftTriggers.Add({Entity,FBox(FVector(L[0],L[1],L[2]),FVector(H[0],H[1],H[2]))});
            }
    }
    // A walk that ends at a teleporter's entry crosses the teleporter's
    // trigger by design, as a walk onto a lift's deck crosses the lift's.
    TArray<TPair<int32,FBox>> TeleportTriggers;
    if (Server)
    {
        auto& Host=Server->GetHost(); const auto& Program=Server->GetProgram(); FQuakeCDefinition Class,Min,Max;
        if (Program.FindField(TEXT("classname"),Class) && Program.FindField(TEXT("absmin"),Min) && Program.FindField(TEXT("absmax"),Max))
            for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
            {
                uint32 Word=0,Low[3],High[3]; float L[3],H[3];
                if (!Host.IsAlive(Entity) || !Host.ReadEntityField(Entity,Class.Offset,1,&Word,Error) || Word>MAX_int32 ||
                    Server->GetRuntime().GetString(static_cast<int32>(Word))!=TEXT("trigger_teleport")) continue;
                if (!Host.ReadEntityField(Entity,Min.Offset,3,Low,Error) || !Host.ReadEntityField(Entity,Max.Offset,3,High,Error)) return false;
                FMemory::Memcpy(L,Low,sizeof(L)); FMemory::Memcpy(H,High,sizeof(H));
                TeleportTriggers.Add({Entity,FBox(FVector(L[0],L[1],L[2]),FVector(H[0],H[1],H[2]))});
            }
    }
    TSet<int32> BoardingExcused;
    auto ExcusedFor=[&](int32 Target) -> const TSet<int32>* {
        if ((LiftTriggers.IsEmpty() && TeleportTriggers.IsEmpty()) || !Nodes.IsValidIndex(Target)) return &SafeTriggers;
        bool bLift=false,bTeleport=false;
        for (int32 L=0; L<Nodes[Target].LinkCount; ++L)
            if (Links.IsValidIndex(Nodes[Target].FirstLink+L))
            { bLift|=Links[Nodes[Target].FirstLink+L].Type==6; bTeleport|=Links[Nodes[Target].FirstLink+L].Type==2; }
        if (!bLift && !bTeleport) return &SafeTriggers;
        const FVector Deck=Nodes[Target].Origin+Height; const FBox Hull(Deck+Mins,Deck+Maxs);
        BoardingExcused=SafeTriggers;
        if (bLift) for (const auto& Lift : LiftTriggers) if (Hull.Intersect(Lift.Value)) BoardingExcused.Add(Lift.Key);
        if (bTeleport) for (const auto& Teleport : TeleportTriggers) if (Hull.Intersect(Teleport.Value)) BoardingExcused.Add(Teleport.Key);
        return &BoardingExcused;
    };
    TArray<FAutomaticDoor> AutomaticDoors;
    if (Server && !CaptureAutomaticDoors(*Server,AutomaticDoors,Error)) return false;
    auto OnFloor=[&](const FVector& Position,FVector& Out) {
        FQuakeCTraceResult Floor; Out=Position;
        if (!Trace.TraceWorldHull(Position,Position-FVector(0,0,18),Mins,Maxs,Floor,Error)) return false;
        if (!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f && Floor.PlaneNormal.Z>=.7) Out=Floor.EndPosition;
        return true;
    };
    for (int32 NodeIndex=0; NodeIndex<Nodes.Num(); ++NodeIndex)
    {
        const FNode& Node=Nodes[NodeIndex];
        FQuakeCTraceResult Hit;
        const FVector Position=Node.Origin+Height;
        if (!Trace.TraceWorldHull(Position,Position,Mins,Maxs,Hit,Error)) return false;
        if (!Hit.bStartSolid && !Hit.bAllSolid) { ++Result.ClearNodes; Result.NodeClear[NodeIndex]=1; }
        for (int32 I=0; I<Node.LinkCount; ++I)
        {
            const FLink& Link=Links[Node.FirstLink+I];
            if (Link.Type==1 && Traversals.IsValidIndex(Link.Traversal))
            {
                const FTraversal& Jump=Traversals[Link.Traversal]; FQuakeCTraceResult Runup,Launch,Landing;
                const FVector Run=Jump.Points[0]+Height,Takeoff=Jump.Points[1]+Height,End=Jump.Points[2]+Height;
                if (!Trace.TraceWorldHull(Position,Run,Mins,Maxs,Runup,Error) ||
                    !Trace.TraceWorldHull(Run,Takeoff,Mins,Maxs,Launch,Error) ||
                    !Trace.TraceWorldHull(End,End,Mins,Maxs,Landing,Error)) return false;
                if (!Runup.bStartSolid && !Runup.bAllSolid && Runup.Fraction>=1.f &&
                    !Launch.bStartSolid && !Launch.bAllSolid && Launch.Fraction>=1.f &&
                    !Landing.bStartSolid && !Landing.bAllSolid && FVector::Dist2D(Takeoff,End)<=256 &&
                    End.Z-Takeoff.Z<=48 && End.Z-Takeoff.Z>=-200)
                    Result.JumpLinkCandidate[Node.FirstLink+I]=1;
            }
            if (Link.Type==6 && Traversals.IsValidIndex(Link.Traversal))
            {
                // A rider waits and rises in this column, from its feet at the
                // bottom to its eyes at the top; never in slime, lava or sky.
                const FVector Board=Traversals[Link.Traversal].Points[1]+Height;
                const double Top=FMath::Max(Board.Z,Traversals[Link.Traversal].Points[2].Z+Height.Z)+22.0;
                bool bFree=false;
                if (!Trace.IsLineFreeOfHazards(FVector(Board.X,Board.Y,Board.Z-23.0),FVector(Board.X,Board.Y,Top),bFree,Error)) return false;
                Result.HarmfulLiquid[Node.FirstLink+I]=!bFree;
            }
            if (Link.Type==3 && Nodes.IsValidIndex(Link.Target))
            {
                FQuakeCTraceResult Entry,Across,Down,Landing;
                const FVector Launch=GetDropLaunch(Link,Node.Origin)+Height, End=GetDropLanding(Link)+Height,
                    AboveEnd(End.X,End.Y,Launch.Z);
                if (!Trace.TraceWorldHull(Position,Launch,Mins,Maxs,Entry,Error) ||
                    !Trace.TraceWorldHull(Launch,AboveEnd,Mins,Maxs,Across,Error) ||
                    !Trace.TraceWorldHull(AboveEnd,End,Mins,Maxs,Down,Error) ||
                    !Trace.TraceWorldHull(End,End,Mins,Maxs,Landing,Error)) return false;
                if (!Entry.bStartSolid && !Entry.bAllSolid && Entry.Fraction>=1.f &&
                    !Across.bStartSolid && !Across.bAllSolid && Across.Fraction>=1.f &&
                    !Down.bStartSolid && !Down.bAllSolid && Down.Fraction>=1.f &&
                    !Landing.bStartSolid && !Landing.bAllSolid && End.Z<Launch.Z)
                    Result.DropLinkCandidate[Node.FirstLink+I]=1;
                else if (Server && !Landing.bStartSolid && !Landing.bAllSolid &&
                    FVector::Dist2D(Position,End)<=256 && End.Z-Position.Z<=18 && End.Z-Position.Z>=-512)
                {
                    // Stock QuakeC charges a hard landing at most five health,
                    // so a deep drop is safe if it lands where the predictor
                    // says. One into water is predicted swimming, which refuses
                    // slime, lava and sky.
                    //
                    // Height is not what makes this screen apply. Half of the
                    // refused drops across the stock maps are type-3 links that
                    // barely fall at all - short ledges and steps in tight
                    // rooms - and demanding a 32-unit fall refused every one of
                    // them even though the predictor walks them. The bound is
                    // now Quake's own 18-unit step on the rise, with the
                    // prediction deciding the rest either way.
                    // Screen triggers on the predicted fall, for the same
                    // reason the walk above does rather than probing endpoints.
                    bool bTrigger=false,bArrived=false,bLiquid=false; TArray<FVector> Path;
                    FVector Standing; if (!OnFloor(Position,Standing)) return false;
                    if (!FQuakeBotWalkProbe::Simulate(Trace,Standing,End,bArrived,Error,1,
                        &Result.SimulatedWalkBounds[Node.FirstLink+I],&bLiquid,288,&Path)) return false;
                    if (bArrived && !bLiquid && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,Path,bTrigger,Error,true,&SafeTriggers)) return false;
                    if (bArrived && !bLiquid && !bTrigger) Result.DropLinkCandidate[Node.FirstLink+I]=2;
                    if (bLiquid)
                    {
                        bool bSwam=false,bSawWater=false; TArray<FVector> SwimPath; bTrigger=false;
                        if (!FQuakeBotWalkProbe::SimulateSwim(Trace,Position,End,bSwam,bSawWater,
                            Result.SimulatedWalkBounds[Node.FirstLink+I],Error,1,nullptr,288,&SwimPath)) return false;
                        if (bSwam && bSawWater && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,SwimPath,bTrigger,Error,true,&SafeTriggers)) return false;
                        if (bSwam && bSawWater && !bTrigger) Result.DropLinkCandidate[Node.FirstLink+I]=2;
                    }
                }
            }
            if (Link.Type!=0) continue;
            ++Result.WalkLinks;
            if (!Trace.TraceWorldHull(Position,Nodes[Link.Target].Origin+Height,Mins,Maxs,Hit,Error)) return false;
            const bool bSwept=!Hit.bStartSolid && !Hit.bAllSolid && Hit.Fraction>=1.f;
            bool bFloored=bSwept;
            if (bSwept)
            {
                // The file's fit to this map is judged on the sweep alone. But
                // a clear sweep can pass over a pit: walk it only if a hull
                // dropped every 16 units along it meets floor within a step, 18
                // units: from anything lower a bot could not climb back out.
                ++Result.ClearWalkLinks;
                const FVector End=Nodes[Link.Target].Origin+Height;
                const int32 Samples=FMath::Max(1,FMath::CeilToInt(FVector::Dist2D(Position,End)/16.0));
                for (int32 S=1; S<Samples && bFloored; ++S)
                {
                    const FVector Point=FMath::Lerp(Position,End,static_cast<double>(S)/Samples); FQuakeCTraceResult Floor;
                    if (!Trace.TraceWorldHull(Point,Point-FVector(0,0,18),Mins,Maxs,Floor,Error)) return false;
                    bFloored=!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f;
                    if (!bFloored && !Floor.bStartSolid && !Floor.bAllSolid)
                    {
                        // Water within a step is no trap: a bot swims up and climbs out.
                        int32 Contents=0;
                        if (!Trace.PointContents(Point-FVector(0,0,24+18),Contents,Error)) return false;
                        bFloored=Contents==-3 || (Contents<=-9 && Contents>=-14);
                    }
                }
            }
            if (bFloored) Result.WalkLinkClear[Node.FirstLink+I]=1;
            else
            {
                // An unsupported walk is left to the movement predictor, which
                // walks on brush entities and falls where a bot would.
                const FVector End=Nodes[Link.Target].Origin+Height,Delta=End-Position,Raise(0,0,2);
                if (!bSwept && FVector::Dist2D(Position,End)>=32 && FVector::Dist2D(Position,End)<=256 && FMath::Abs(Delta.Z)<=64)
                {
                    FQuakeCTraceResult Raised;
                    if (!Trace.TraceWorldHull(Position+Raise,End+Raise,Mins,Maxs,Raised,Error)) return false;
                    if (!Raised.bStartSolid && !Raised.bAllSolid && Raised.Fraction>=1.f)
                        Result.TolerantWalkCandidate[Node.FirstLink+I]=1;
                    else if (Server && Delta.Z<0 && Delta.Z>=-32)
                    {
                        // A shallow descending stair can intersect a diagonal
                        // hull sweep although normal step movement can cross it.
                        const FVector From=Position+Raise,To=End+Raise,Across(To.X,To.Y,From.Z);
                        FQuakeCTraceResult Horizontal,Down;
                        if (!Trace.TraceWorldHull(From,Across,Mins,Maxs,Horizontal,Error) ||
                            !Trace.TraceWorldHull(Across,To,Mins,Maxs,Down,Error)) return false;
                        bool bSupported=!Horizontal.bStartSolid && !Horizontal.bAllSolid && Horizontal.Fraction>=1.f &&
                            !Down.bStartSolid && !Down.bAllSolid && Down.Fraction>=1.f;
                        const int32 Samples=FMath::CeilToInt(FVector::Dist2D(From,To)/16.0);
                        for (int32 S=0; bSupported && S<=Samples; ++S)
                        {
                            const FVector Foot=FMath::Lerp(From,To,static_cast<double>(S)/Samples)-Height;
                            FQuakeCTraceResult Floor;
                            if (!Trace.TraceWorldHull(Foot+FVector(0,0,16),Foot-FVector(0,0,32),FVector::ZeroVector,FVector::ZeroVector,Floor,Error)) return false;
                            bSupported=!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f && Floor.PlaneNormal.Z>=.7;
                        }
                        if (bSupported)
                        {
                            bool bNearbyTrigger=false;
                            if (!FQuakeBotWalkProbe::HasNearbyTrigger(*Server,Position,End,bNearbyTrigger,Error,true,ExcusedFor(Link.Target))) return false;
                            if (!bNearbyTrigger) Result.TolerantWalkCandidate[Node.FirstLink+I]=2;
                        }
                    }
                }
                // Steps, stairs and slopes that the fixed-height sweeps catch on:
                // let the movement predictor walk any remaining one up to 128
                // units of rise, as the follower would, with the same guards.
                // A link between two points under water is a swim, and a swim
                // climbs or sinks as far as the water goes: E2M1's flooded shaft
                // rises 280 units from its floor to the pickup under the hatch,
                // past the walk screens' 128-unit bound, and nothing else reaches
                // that pickup. Predict the swim for links whose ends are both
                // submerged, at any height the predictor's swim will cover.
                if (Server && !Result.TolerantWalkCandidate[Node.FirstLink+I] && FMath::Abs(Delta.Z)>128 && FMath::Abs(Delta.Z)<=512 &&
                    FVector::Dist2D(Position,End)<=256)
                {
                    int32 Here=0,There=0;
                    if (!Trace.PointContents(Position,Here,Error) || !Trace.PointContents(End,There,Error)) return false;
                    if (Here==-3 && There==-3)
                    {
                        bool bSwam=false,bSawWater=false,bTrigger=false; TArray<FVector> SwimPath;
                        if (!FQuakeBotWalkProbe::SimulateSwim(Trace,Position,End,bSwam,bSawWater,
                            Result.SimulatedWalkBounds[Node.FirstLink+I],Error,1,nullptr,288,&SwimPath)) return false;
                        if (bSwam && bSawWater && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,SwimPath,bTrigger,Error,true,ExcusedFor(Link.Target))) return false;
                        if (bSwam && bSawWater && !bTrigger) Result.TolerantWalkCandidate[Node.FirstLink+I]=5;
                    }
                }
                if (Server && !Result.TolerantWalkCandidate[Node.FirstLink+I] && FVector::Dist2D(Position,End)>=32 &&
                    FVector::Dist2D(Position,End)<=256 && FMath::Abs(Delta.Z)<=128)
                {
                    // Judge triggers on the route the prediction actually
                    // walks, not on a probe of its two endpoints: that tests
                    // one box spanning the whole axis-aligned span, so a
                    // trigger anywhere in that rectangle refused the walk even
                    // when the route passes nowhere near it. It was the single
                    // largest cause of refused walks on the episode maps. The
                    // far-walk branch below already screens its real path.
                    bool bTrigger=false,bArrived=false,bLiquid=false; TArray<FVector> Path;
                    FVector Standing; if (!OnFloor(Position,Standing)) return false;
                    if (!FQuakeBotWalkProbe::Simulate(Trace,Standing,End,bArrived,Error,1,
                        &Result.SimulatedWalkBounds[Node.FirstLink+I],&bLiquid,288,&Path)) return false;
                    if (bArrived && !bLiquid && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,Path,bTrigger,Error,true,ExcusedFor(Link.Target))) return false;
                    if (bArrived && !bLiquid && !bTrigger) Result.TolerantWalkCandidate[Node.FirstLink+I]=4;
                    if (bLiquid)
                    {
                        bool bSwam=false,bSawWater=false; TArray<FVector> SwimPath; bTrigger=false;
                        if (!FQuakeBotWalkProbe::SimulateSwim(Trace,Position,End,bSwam,bSawWater,
                            Result.SimulatedWalkBounds[Node.FirstLink+I],Error,1,nullptr,288,&SwimPath)) return false;
                        if (bSwam && bSawWater && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,SwimPath,bTrigger,Error,true,ExcusedFor(Link.Target))) return false;
                        if (bSwam && bSawWater && !bTrigger) Result.TolerantWalkCandidate[Node.FirstLink+I]=5;
                    }
                }
                // A door that opens as a player walks at it is no wall. The
                // predictions above sweep against it where it stands, closed,
                // and every one jams against its face: on E1M2 a single such
                // walk holds twenty items behind it. Walk the world without
                // the doors this walk opens on its way, and admit the result
                // only if nothing else solid lies where it went and the doors'
                // open positions leave its path clear.
                if (Server && !Result.TolerantWalkCandidate[Node.FirstLink+I] && !AutomaticDoors.IsEmpty() &&
                    FVector::Dist2D(Position,End)<=512 && FMath::Abs(Delta.Z)<=128)
                {
                    FBox Way(ForceInit); Way+=Position+Mins; Way+=Position+Maxs; Way+=End+Mins; Way+=End+Maxs;
                    TArray<int32> Ignored; TArray<FOpeningDoor> Passed; bool bShut=false;
                    for (const FAutomaticDoor& Door : AutomaticDoors)
                    {
                        if (!Way.Intersect(Door.Bounds)) continue;
                        const FDoorOpener Opener{Door.Field,FVector::ZeroVector};
                        if (!IsDoorOpenedOnTheWay(Node.Origin,Nodes[Link.Target].Origin,Door.Bounds,MakeArrayView(&Opener,1))) { bShut=true; break; }
                        Ignored.Add(Door.Entity); Passed.Add({Door.Entity,Door.Generation});
                    }
                    if (!bShut && !Passed.IsEmpty())
                    {
                        bool bArrived=false,bLiquid=false,bTrigger=false,bBlocked=false; TArray<FVector> Path; FBox Bounds(ForceInit);
                        FVector Standing; if (!OnFloor(Position,Standing)) return false;
                        if (!FQuakeBotWalkProbe::Simulate(Trace,Standing,End,bArrived,Error,0,&Bounds,&bLiquid,288,&Path)) return false;
                        if (bArrived && !bLiquid && !Trace.HasSolidEntityInBox(Bounds,1,bBlocked,Error,TConstArrayView<int32>(Ignored))) return false;
                        if (bArrived && !bLiquid && !bBlocked && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,Path,bTrigger,Error,true,ExcusedFor(Link.Target))) return false;
                        bool bClearOfOpenDoors=true;
                        for (const FVector& Point : Path)
                            for (const FAutomaticDoor& Door : AutomaticDoors)
                                if (Ignored.Contains(Door.Entity) && FBox(Point+Mins,Point+Maxs).Intersect(Door.OpenBounds)) bClearOfOpenDoors=false;
                        if (bArrived && !bLiquid && !bBlocked && !bTrigger && bClearOfOpenDoors)
                        {
                            Result.TolerantWalkCandidate[Node.FirstLink+I]=7;
                            Result.SimulatedWalkBounds[Node.FirstLink+I]=Bounds;
                            Result.OpeningDoors[Node.FirstLink+I]=MoveTemp(Passed);
                        }
                    }
                }
                if (Server && !Result.TolerantWalkCandidate[Node.FirstLink+I] && FVector::Dist2D(Position,End)>256 &&
                    FVector::Dist2D(Position,End)<=512 && FMath::Abs(Delta.Z)<=160)
                {
                    bool bArrived=false,bLiquid=false,bTrigger=false; TArray<FVector> Path;
                    FVector Standing; if (!OnFloor(Position,Standing)) return false;
                    if (!FQuakeBotWalkProbe::Simulate(Trace,Standing,End,bArrived,Error,1,
                        &Result.SimulatedWalkBounds[Node.FirstLink+I],&bLiquid,288,&Path)) return false;
                    if (bArrived && !bLiquid && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,Path,bTrigger,Error,true,ExcusedFor(Link.Target))) return false;
                    if (bArrived && !bLiquid && !bTrigger) Result.TolerantWalkCandidate[Node.FirstLink+I]=6;
                }
            }
        }
    }
    // A file's jump arc can be obstructed although a real run-up and jump
    // land, for example when its recorded landing sits inside a ledge's side.
    // Predict the actual run, takeoff and landing instead, along the file's
    // jump line. The follower leaps on the first frame past its takeoff
    // point, anywhere within a frame's travel after it, depending on where
    // its frames fall. Host frames run at up to 72 Hz and slow down with
    // the frame rate, and per-frame gravity lowers a slower frame's arc. So
    // sample that phase at both ends: start the run-up at 2-unit steps
    // across one frame's travel, at 72 and at 30 Hz, and require all to land.
    if (Server && Server->GetHost().IsAlive(1))
        for (int32 From=0; From<Nodes.Num(); ++From)
            for (int32 I=0; I<Nodes[From].LinkCount; ++I)
            {
                const int32 Edge=Nodes[From].FirstLink+I; const FLink& Link=Links[Edge];
                if (!IsJumpLink(Link.Type) || !Traversals.IsValidIndex(Link.Traversal) ||
                    !Result.NodeClear[From] || !Result.NodeClear[Link.Target]) continue;
                const FTraversal& Jump=Traversals[Link.Traversal];
                // A file's jump that is open as recorded is followed through
                // its own points, at whatever speed and heading the bot comes
                // in with. Over lava or slime that kills: on DM4 bots ran
                // across the start of the jump over the pit, turned back to
                // its take-off and leapt sideways into the lava one time in
                // six. Such a jump is predicted like the rest, so that the
                // bot settles at its run-up and leaps only on the ground and
                // running along it; the others keep the file's.
                if (Result.JumpLinkCandidate[Edge])
                {
                    const FVector Lip=Jump.Points[1]+Height,Across=Jump.Points[2]+Height;
                    bool bBurning=false;
                    for (const double Fraction : {.25,.5,.75})
                    {
                        const FVector Above=Lip+(Across-Lip)*Fraction; FQuakeCTraceResult Down; bool bFree=true;
                        if (!Trace.TraceWorldHull(Above,Above-FVector(0,0,4096),Mins,Maxs,Down,Error)) return false;
                        if (Down.bStartSolid || Down.bAllSolid) continue;
                        if (!Trace.IsLineFreeOfHazards(Above,Down.EndPosition+FVector(0,0,Mins.Z+1.0),bFree,Error)) return false;
                        if (!bFree) { bBurning=true; break; }
                    }
                    if (!bBurning) continue;
                }
                const FVector Destination=Nodes[Link.Target].Origin+Height,Base=Jump.Points[1]+Height;
                const FVector Direction=(Destination-Base).GetSafeNormal2D();
                if (Direction.IsNearlyZero() || FVector::Dist2D(Base,Destination)>320 ||
                    Destination.Z-Base.Z>48 || Destination.Z-Base.Z<-200) continue;
                // The run-up starts behind the file's first point. Forty units
                // back leaves no room to take off any earlier than the file's
                // take-off, and a take-off that late meets the face of a
                // ledge before the jump has risen above it: every barrier
                // jump round E1M1's start was refused so, although a plain
                // running jump from a stride further back lands. Try longer
                // run-ups and earlier take-offs too.
                bool bFound=false;
                for (const double Back : {40.0,80.0,120.0})
                {
                if (bFound) break;
                const FVector Hanging=Jump.Points[0]+Height-Direction*Back;
                FQuakeCTraceResult RunupHull,Approach;
                if (!Trace.TraceWorldHull(Hanging,Hanging,Mins,Maxs,RunupHull,Error) ||
                    !Trace.TraceWorldHull(Nodes[From].Origin+Height,Hanging,Mins,Maxs,Approach,Error)) return false;
                if (RunupHull.bStartSolid || RunupHull.bAllSolid || Approach.bStartSolid || Approach.bAllSolid || Approach.Fraction<1.f) continue;
                // The run-up must stand on floor, not hang over a drop; the
                // follower settles there and the prediction starts there.
                FQuakeCTraceResult Below;
                if (!Trace.TraceWorldHull(Hanging,Hanging-FVector(0,0,2),Mins,Maxs,Below,Error)) return false;
                if (Below.bStartSolid || Below.bAllSolid || Below.Fraction>=1.f || Below.PlaneNormal.Z<.7) continue;
                const FVector Runup=Below.EndPosition;
                for (double Offset : {0.0,4.0,-4.0,8.0,-8.0,12.0,-12.0,16.0,-16.0,20.0,-24.0,24.0,-32.0,-40.0,-48.0})
                {
                    const FVector Takeoff=Base+Direction*Offset;
                    if (FVector::DotProduct(Takeoff-Runup,Direction)<66.0) continue;
                    FBox Bounds(ForceInit); bool bValid=true;
                    for (const float Frame : {1.f/72.f,1.f/30.f})
                        for (double Phase=0.0; Phase<=320.0*Frame && bValid; Phase+=2.0)
                        {
                            bool bArrived=false,bLiquid=false,bTrigger=false; FBox Box(ForceInit); TArray<FVector> Path;
                            if (!FQuakeBotWalkProbe::SimulateJump(Trace,Runup+Direction*Phase,Takeoff,Destination,bArrived,Error,1,&Box,&bLiquid,&Path,Frame)) return false;
                            if (bArrived && !bLiquid && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,Path,bTrigger,Error,true)) return false;
                            if (!bArrived || bLiquid || bTrigger) bValid=false;
                            else Bounds+=Box;
                        }
                    if (!bValid) continue;
                    Result.JumpLinkCandidate[Edge]=2; Result.SimulatedJumps[Edge]={Runup,Takeoff};
                    Result.SimulatedWalkBounds[Edge]=Bounds; bFound=true; break;
                }
                }
                // The file's jump line can run from a point a bot cannot stand
                // behind. Try the line a player would take instead: from the
                // node itself, run-ups behind it and take-offs along the way
                // to the target, with the same frame-phase and rate demands.
                if (!bFound)
                {
                    FQuakeCTraceResult Settle; FVector Standing=Nodes[From].Origin+Height;
                    if (!Trace.TraceWorldHull(Standing,Standing-FVector(0,0,18),Mins,Maxs,Settle,Error)) return false;
                    if (!Settle.bStartSolid && !Settle.bAllSolid && Settle.Fraction<1.f && Settle.PlaneNormal.Z>=.7) Standing=Settle.EndPosition;
                    const FVector Line=(Destination-Standing).GetSafeNormal2D();
                    for (const double Back : {0.0,32.0,64.0,96.0,128.0})
                    {
                        if (bFound || Line.IsNearlyZero()) break;
                        const FVector Behind=Standing-Line*Back;
                        FQuakeCTraceResult Hull,Approach,Below;
                        if (!Trace.TraceWorldHull(Behind,Behind,Mins,Maxs,Hull,Error) ||
                            !Trace.TraceWorldHull(Standing,Behind,Mins,Maxs,Approach,Error) ||
                            !Trace.TraceWorldHull(Behind,Behind-FVector(0,0,2),Mins,Maxs,Below,Error)) return false;
                        if (Hull.bStartSolid || Hull.bAllSolid || Approach.bStartSolid || Approach.bAllSolid || Approach.Fraction<1.f ||
                            Below.bStartSolid || Below.bAllSolid || Below.Fraction>=1.f || Below.PlaneNormal.Z<.7) continue;
                        const FVector Runup=Below.EndPosition;
                        // Take-offs along the way, and for a long jump the file's own
                        // take-off near the edge, which is where the gap is narrowest.
                        TArray<FVector,TInlineAllocator<9>> Takeoffs;
                        for (const double Fraction : {0.15,0.25,0.35,0.45,0.55})
                        { const FVector Along=Standing+(Destination-Standing)*Fraction; Takeoffs.Add(FVector(Along.X,Along.Y,Runup.Z)); }
                        for (const double Offset : {0.0,-8.0,-16.0,8.0})
                        { const FVector Lip=Base+Direction*Offset; Takeoffs.Add(FVector(Lip.X,Lip.Y,Runup.Z)); }
                        for (const FVector& Takeoff : Takeoffs)
                        {
                            if (FVector::DotProduct(Takeoff-Runup,Line)<66.0) continue;
                            FBox Bounds(ForceInit); bool bValid=true;
                            for (const float Frame : {1.f/72.f,1.f/30.f})
                                for (double Phase=0.0; Phase<=320.0*Frame && bValid; Phase+=2.0)
                                {
                                    bool bArrived=false,bLiquid=false,bTrigger=false; FBox Box(ForceInit); TArray<FVector> Path;
                                    if (!FQuakeBotWalkProbe::SimulateJump(Trace,Runup+Line*Phase,Takeoff,Destination,bArrived,Error,1,&Box,&bLiquid,&Path,Frame)) return false;
                                    if (bArrived && !bLiquid && !FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,Path,bTrigger,Error,true)) return false;
                                    if (!bArrived || bLiquid || bTrigger) bValid=false;
                                    else Bounds+=Box;
                                }
                            if (!bValid) continue;
                            Result.JumpLinkCandidate[Edge]=2; Result.SimulatedJumps[Edge]={Runup,Takeoff};
                            Result.SimulatedWalkBounds[Edge]=Bounds; bFound=true; break;
                        }
                    }
                }
            }
    // Every simulation above swept against the live brush entities. Remember
    // the inert, stationary ones each path box overlaps, so that only a
    // changed or new obstruction blocks the link when it is planned.
    TArray<FKnownBrush> KnownBrushes;
    if (Server && !CaptureKnownBrushes(*Server,KnownBrushes,Error)) return false;
    for (int32 Edge=0; Edge<Links.Num() && !KnownBrushes.IsEmpty(); ++Edge)
    {
        const uint8 Walk=Result.TolerantWalkCandidate[Edge];
        if (Result.DropLinkCandidate[Edge]!=2 && Result.JumpLinkCandidate[Edge]!=2 && Walk!=4 && Walk!=5 && Walk!=6) continue;
        if (!Result.SimulatedWalkBounds[Edge].IsValid) continue;
        for (const FKnownBrush& Brush : KnownBrushes)
            if (Result.SimulatedWalkBounds[Edge].Intersect(Brush.Bounds)) Result.SimulatedBrushes[Edge].Add(Brush);
    }
    // A train link is ridden on a func_train whose path corners put its
    // deck beside both ends. The file names no entity, so find the train
    // whose track serves the pair: at some corner the deck's top is level
    // with the boarding node and close beside it, and at another with the
    // node it reaches. A train's mins sit on each corner as it stops there.
    if (Server)
    {
        auto& Host=Server->GetHost(); const auto& Program=Server->GetProgram();
        FQuakeCDefinition Class,Target,Name,Origin,Min,Max,Solid;
        if (Program.FindField(TEXT("classname"),Class) && Program.FindField(TEXT("target"),Target) && Program.FindField(TEXT("targetname"),Name) &&
            Program.FindField(TEXT("origin"),Origin) && Program.FindField(TEXT("mins"),Min) && Program.FindField(TEXT("maxs"),Max) &&
            Program.FindField(TEXT("solid"),Solid))
        {
            auto Text=[&](int32 E,const FQuakeCDefinition& F) { uint32 W=0; FString Ignored;
                return Host.ReadEntityField(E,F.Offset,1,&W,Ignored) && W<=MAX_int32 ? Server->GetRuntime().GetString(static_cast<int32>(W)) : FString(); };
            auto Vec=[&](int32 E,const FQuakeCDefinition& F) { uint32 W[3]={0,0,0}; float V[3]; FString Ignored;
                Host.ReadEntityField(E,F.Offset,3,W,Ignored); FMemory::Memcpy(V,W,sizeof(V)); return FVector(V[0],V[1],V[2]); };
            struct FTrain { int32 Entity; uint64 Generation; TArray<FBox> Decks; };
            TArray<FTrain> Trains;
            for (int32 Entity=Server->GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
            {
                if (!Host.IsAlive(Entity)) continue;
                const FString ClassName=Text(Entity,Class);
                if (ClassName!=TEXT("train") && ClassName!=TEXT("func_train")) continue;
                uint32 SolidWord=0; float Solidity=0; FString Ignored;
                if (!Host.ReadEntityField(Entity,Solid.Offset,1,&SolidWord,Ignored)) continue;
                FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity)); if (Solidity!=4.f) continue;
                const FVector Size=Vec(Entity,Max)-Vec(Entity,Min);
                if (Size.ContainsNaN() || Size.X<=0 || Size.Y<=0 || Size.Z<=0) continue;
                FTrain Train{Entity,Host.GetEntityGeneration(Entity),{}};
                FString Next=Text(Entity,Target);
                TSet<FString> Seen;
                while (!Next.IsEmpty() && !Seen.Contains(Next) && Train.Decks.Num()<16)
                {
                    Seen.Add(Next); int32 Corner=INDEX_NONE;
                    for (int32 E=Server->GetMaxClients()+1; E<Host.GetEntityCount() && Corner==INDEX_NONE; ++E)
                        if (Host.IsAlive(E) && Text(E,Name)==Next) Corner=E;
                    if (Corner==INDEX_NONE) break;
                    const FVector At=Vec(Corner,Origin);
                    Train.Decks.Add(FBox(At,At+Size));
                    Next=Text(Corner,Target);
                }
                if (Train.Decks.Num()>=2) Trains.Add(MoveTemp(Train));
            }
            auto Beside=[&](const FBox& Deck,const FVector& Floor) {
                const double DX=FMath::Max3(Deck.Min.X-Floor.X,0.0,Floor.X-Deck.Max.X);
                const double DY=FMath::Max3(Deck.Min.Y-Floor.Y,0.0,Floor.Y-Deck.Max.Y);
                return DX*DX+DY*DY<=96.0*96.0 && FMath::Abs(Deck.Max.Z-Floor.Z)<=24.0;
            };
            for (int32 Edge=0; Edge<Links.Num() && !Trains.IsEmpty(); ++Edge)
            {
                if (Links[Edge].Type!=7 || !Nodes.IsValidIndex(Links[Edge].Target)) continue;
                int32 From=INDEX_NONE;
                for (int32 N=0; N<Nodes.Num() && From==INDEX_NONE; ++N)
                    if (Edge>=Nodes[N].FirstLink && Edge<Nodes[N].FirstLink+Nodes[N].LinkCount) From=N;
                if (From==INDEX_NONE) continue;
                for (const FTrain& Train : Trains)
                {
                    int32 Board=INDEX_NONE,Leave=INDEX_NONE;
                    for (int32 C=0; C<Train.Decks.Num(); ++C)
                    {
                        if (Board==INDEX_NONE && Beside(Train.Decks[C],Nodes[From].Origin)) Board=C;
                        else if (Leave==INDEX_NONE && Beside(Train.Decks[C],Nodes[Links[Edge].Target].Origin)) Leave=C;
                    }
                    if (Board==INDEX_NONE || Leave==INDEX_NONE) continue;
                    Result.TrainLinks[Edge]={Train.Entity,Train.Generation,Train.Decks[Board],Train.Decks[Leave]};
                    break;
                }
            }
        }
    }
    // A stock Quake secret door may block an otherwise walkable link. Record
    // only an unambiguous, live door whose QuakeC pain callback opens it.
    if (Server && Server->GetHost().IsAlive(1))
    {
        auto& Host=Server->GetHost(); const auto& Program=Server->GetProgram();
        FQuakeCDefinition Class,Pain,Solid,Damage,Origin,Min,Max;
        const int32 SecretUse=Program.FindFunction(TEXT("fd_secret_use"));
        if (SecretUse>0 && Program.FindField(TEXT("classname"),Class) && Program.FindField(TEXT("th_pain"),Pain) &&
            Program.FindField(TEXT("solid"),Solid) && Program.FindField(TEXT("takedamage"),Damage) &&
            Program.FindField(TEXT("origin"),Origin) && Program.FindField(TEXT("absmin"),Min) && Program.FindField(TEXT("absmax"),Max))
        {
            auto ReadVector=[&](int32 E,const FQuakeCDefinition& Field,FVector& Out) {
                uint32 Words[3]; float V[3]; if (!Host.ReadEntityField(E,Field.Offset,3,Words,Error)) return false;
                FMemory::Memcpy(V,Words,sizeof(V)); Out=FVector(V[0],V[1],V[2]); return !Out.ContainsNaN();
            };
            TArray<FSecretDoorLink> Doors;
            for (int32 E=Server->GetMaxClients()+1; E<Host.GetEntityCount(); ++E)
            {
                if (!Host.IsAlive(E)) continue;
                uint32 ClassWord=0,PainWord=0,SolidWord=0,DamageWord=0; float Solidity=0,CanDamage=0;
                if (!Host.ReadEntityField(E,Class.Offset,1,&ClassWord,Error) || !Host.ReadEntityField(E,Pain.Offset,1,&PainWord,Error) ||
                    !Host.ReadEntityField(E,Solid.Offset,1,&SolidWord,Error) || !Host.ReadEntityField(E,Damage.Offset,1,&DamageWord,Error)) return false;
                FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity)); FMemory::Memcpy(&CanDamage,&DamageWord,sizeof(CanDamage));
                if (ClassWord>MAX_int32 || !QuakeBotDevices::IsDoor(Server->GetRuntime().GetString(static_cast<int32>(ClassWord))) ||
                    PainWord!=static_cast<uint32>(SecretUse) || Solidity!=4.f || !FMath::IsFinite(CanDamage) || CanDamage<=0.f) continue;
                FSecretDoorLink Door; FVector Lower,Upper;
                Door.Entity=E; Door.Generation=Host.GetEntityGeneration(E);
                if (!ReadVector(E,Origin,Door.ClosedOrigin) || !ReadVector(E,Min,Lower) || !ReadVector(E,Max,Upper)) return false;
                Door.ClosedBounds=FBox(Lower,Upper); if (Door.ClosedBounds.IsValid) Doors.Add(Door);
            }
            for (int32 From=0; From<Nodes.Num() && !Doors.IsEmpty(); ++From)
                for (int32 I=0; I<Nodes[From].LinkCount; ++I)
                {
                    const int32 Edge=Nodes[From].FirstLink+I; const FLink& Link=Links[Edge];
                    if (Link.Type!=0 || !Result.NodeClear[From] || !Result.NodeClear[Link.Target]) continue;
                    const FVector Start=Nodes[From].Origin+Height,End=Nodes[Link.Target].Origin+Height;
                    if (FVector::Dist2D(Start,End)<32 || FVector::Dist2D(Start,End)>256 || FMath::Abs(Start.Z-End.Z)>32) continue;
                    FBox Broad(ForceInit); Broad+=Start+Mins; Broad+=Start+Maxs; Broad+=End+Mins; Broad+=End+Maxs;
                    if (!Doors.ContainsByPredicate([&](const FSecretDoorLink& Door) { return Broad.Intersect(Door.ClosedBounds); })) continue;
                    bool bArrived=false,bLiquid=false,bTrigger=false; FBox WalkBounds(ForceInit); TArray<FVector> Path;
                    if (!FQuakeBotWalkProbe::Simulate(Trace,Start,End,bArrived,Error,0,&WalkBounds,&bLiquid,288,&Path)) return false;
                    if (!bArrived || bLiquid) continue;
                    if (!FQuakeBotWalkProbe::HasTriggerAlongPath(*Server,Path,bTrigger,Error,true)) return false;
                    if (bTrigger) continue;
                    int32 Matches=0; FSecretDoorLink Match;
                    for (const FSecretDoorLink& Door : Doors)
                    {
                        if (!WalkBounds.Intersect(Door.ClosedBounds)) continue;
                        bool bOther=false; if (!Trace.HasSolidEntityInBox(WalkBounds,1,bOther,Error,Door.Entity)) return false;
                        if (bOther) continue;
                        bool bHitDoor=false;
                        for (int32 P=1; P<Path.Num() && !bHitDoor; ++P)
                        {
                            FBox Segment(ForceInit); Segment+=Path[P-1]+Mins; Segment+=Path[P-1]+Maxs; Segment+=Path[P]+Mins; Segment+=Path[P]+Maxs;
                            if (!Segment.Intersect(Door.ClosedBounds)) continue;
                            FQuakeCTraceResult Contact;
                            const FVector ProbeRaise(0,0,2);
                            if (!Trace.TraceEntityHull(Path[P-1]+ProbeRaise,Path[P]+ProbeRaise,Mins,Maxs,0,1,Contact,Error)) return false;
                            // A secret brush can also be a floor. Only classify
                            // a forward-facing side hit as a door to shoot.
                            bHitDoor=Contact.HitEntity==Door.Entity && !Contact.bStartSolid && !Contact.bAllSolid &&
                                Contact.Fraction<1.f && FMath::Abs(Contact.PlaneNormal.Z)<.7f;
                        }
                        if (bHitDoor) { ++Matches; Match=Door; Match.WalkBounds=WalkBounds; }
                    }
                    if (Matches==1) Result.SecretDoors[Edge]=Match;
                }
        }
    }
    if (Server && !RefreshReachability(*Server,Result,Error)) return false;
    // The straight, fixed-height test is deliberately conservative on
    // sloped floors. These provisional cutoffs reject the known E2M6 mismatch
    // while permitting the six original deathmatch maps; individual blocked
    // links remain marked and must not be treated as verified walks.
    Result.bCompatible=Result.WalkLinks>0 && Result.ClearNodes*100>=Result.Nodes*80 &&
        Result.ClearWalkLinks*100>=Result.WalkLinks*65;
    Out=MoveTemp(Result); return true;
}
