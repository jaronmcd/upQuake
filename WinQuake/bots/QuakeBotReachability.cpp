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
#include "QuakeBotButtons.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotTeleports.h"
#include "QuakeCServer.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    // Exact field words, not time or a hash: a switch can change topology
    // without advancing the server clock. Players and projectiles are live
    // route obstructions, not changes to the map's structural way back.
    bool CaptureReachabilityState(FQuakeCServer& Server,TArray<uint32>& Out,FString& Error)
    {
        const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
        FQuakeCDefinition Class;
        if (!Program.FindField(TEXT("classname"),Class)) return true;
        TArray<TPair<int32,int32>> Fields;
        for (const TCHAR* Name : {TEXT("targetname"),TEXT("target"),TEXT("killtarget"),TEXT("solid"),TEXT("touch"),TEXT("use"),
            TEXT("wait"),TEXT("delay"),TEXT("spawnflags"),TEXT("health"),TEXT("items"),TEXT("owner"),TEXT("enemy"),TEXT("model"),
            TEXT("state"),TEXT("think"),TEXT("nextthink"),TEXT("trigger_field")})
        {
            FQuakeCDefinition Field;
            if (Program.FindField(Name,Field)) Fields.Emplace(Field.Offset,1);
        }
        for (const TCHAR* Name : {TEXT("mins"),TEXT("maxs"),TEXT("absmin"),TEXT("absmax"),TEXT("movedir"),
            TEXT("origin"),TEXT("pos1"),TEXT("pos2"),TEXT("velocity")})
        {
            FQuakeCDefinition Field;
            if (Program.FindField(Name,Field)) Fields.Emplace(Field.Offset,3);
        }
        FQuakeCDefinition TriggerField,Enemy,Think,NextThink,LocalTime,TargetName;
        const bool bTriggerField=Program.FindField(TEXT("trigger_field"),TriggerField),bEnemy=Program.FindField(TEXT("enemy"),Enemy);
        const bool bTargetName=Program.FindField(TEXT("targetname"),TargetName);
        const bool bTiming=Program.FindField(TEXT("think"),Think) && Program.FindField(TEXT("nextthink"),NextThink) && Program.FindField(TEXT("ltime"),LocalTime);
        TArray<int32> ReferencedTriggers;
        auto Capture=[&](int32 Entity)->bool {
            const uint64 Generation=Host.GetEntityGeneration(Entity);
            Out.Add(Entity); Out.Add(static_cast<uint32>(Generation)); Out.Add(static_cast<uint32>(Generation>>32));
            Out.Add(Host.IsAlive(Entity));
            if (!Host.IsAlive(Entity)) return true;
            for (const auto& Field : Fields)
            {
                const int32 Start=Out.AddUninitialized(Field.Value);
                if (!Host.ReadEntityField(Entity,Field.Key,Field.Value,Out.GetData()+Start,Error)) return false;
            }
            if (bTiming)
            {
                uint32 Function=0,NextWord=0,TimeWord=0; float Next=0,Time=0;
                if (!Host.ReadEntityField(Entity,Think.Offset,1,&Function,Error) ||
                    !Host.ReadEntityField(Entity,NextThink.Offset,1,&NextWord,Error) ||
                    !Host.ReadEntityField(Entity,LocalTime.Offset,1,&TimeWord,Error)) return false;
                FMemory::Memcpy(&Next,&NextWord,sizeof(Next)); FMemory::Memcpy(&Time,&TimeWord,sizeof(Time));
                Out.Add(Function!=0 && Next>Time);
            }
            return true;
        };
        // Clients can be named target recipients too. Their movement is not
        // structural state, but adding a matching name invalidates an opener.
        if (bTargetName)
            for (int32 Client=1; Client<=Server.GetMaxClients(); ++Client)
            {
                if (!Host.IsAlive(Client)) continue;
                uint32 NameWord=0,ClassWord=0;
                if (!Host.ReadEntityField(Client,TargetName.Offset,1,&NameWord,Error)) return false;
                if (NameWord==0) continue;
                if (!Host.ReadEntityField(Client,Class.Offset,1,&ClassWord,Error)) return false;
                const uint64 Generation=Host.GetEntityGeneration(Client);
                Out.Add(MAX_uint32-2); Out.Add(ClassWord); Out.Add(Client);
                Out.Add(static_cast<uint32>(Generation)); Out.Add(static_cast<uint32>(Generation>>32)); Out.Add(NameWord);
            }
        for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
        {
            if (!Host.IsAlive(Entity)) continue;
            uint32 Word=0;
            if (!Host.ReadEntityField(Entity,Class.Offset,1,&Word,Error)) return false;
            if (Word>MAX_int32) continue;
            const FString Name=Server.GetRuntime().GetString(static_cast<int32>(Word));
            if (!QuakeBotDevices::IsDoor(Name) && Name!=TEXT("trigger_once") &&
                Name!=TEXT("trigger_multiple") && !QuakeBotDevices::IsPlat(Name) && Name!=TEXT("plat_trigger") &&
                Name!=TEXT("trigger_teleport") && Name!=TEXT("trigger_push") && Name!=TEXT("info_teleport_destination"))
            {
                // A named non-door can turn a formerly safe multi_touch into
                // a mixed action. Its identity and name matter even though
                // its other state cannot make it an ordinary door opener.
                uint32 NameWord=0;
                if (bTargetName && !Host.ReadEntityField(Entity,TargetName.Offset,1,&NameWord,Error)) return false;
                if (NameWord!=0)
                {
                    const uint64 Generation=Host.GetEntityGeneration(Entity);
                    Out.Add(MAX_uint32-1); Out.Add(Word); Out.Add(Entity);
                    Out.Add(static_cast<uint32>(Generation)); Out.Add(static_cast<uint32>(Generation>>32)); Out.Add(NameWord);
                }
                continue;
            }
            Out.Add(Word);
            if (!Capture(Entity)) return false;
            // Stock automatic door/lift fields have no classname. Their
            // identity and callbacks are part of the return-route proof too.
            if ((bTriggerField && QuakeBotDevices::IsDoor(Name)) || (bEnemy && QuakeBotDevices::IsPlat(Name)))
            {
                uint32 Reference=0; const auto& Field=QuakeBotDevices::IsPlat(Name) ? Enemy : TriggerField;
                if (!Host.ReadEntityField(Entity,Field.Offset,1,&Reference,Error)) return false;
                if (Reference>static_cast<uint32>(Server.GetMaxClients()) && Reference<static_cast<uint32>(Host.GetEntityCount()))
                    ReferencedTriggers.AddUnique(static_cast<int32>(Reference));
            }
        }
        Out.Add(MAX_uint32); ReferencedTriggers.Sort();
        for (int32 Entity : ReferencedTriggers) if (!Capture(Entity)) return false;
        return true;
    }
}

bool FQuakeBotNavigation::RefreshReachability(FQuakeCServer& Server,FWorldFit& Result,FString& Error,
    const FQuakeBotTeleports* Teleports,const FQuakeBotPlatforms* Platforms) const
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBot_RefreshReachability);
    Error.Reset();
    if (Result.bGenerated) return true;
    if (Result.NodeClear.Num()!=Nodes.Num() || Result.WalkLinkClear.Num()!=Links.Num() ||
        Result.TolerantWalkCandidate.Num()!=Links.Num() || Result.SecretDoors.Num()!=Links.Num() ||
        Result.JumpLinkCandidate.Num()!=Links.Num() || Result.DropLinkCandidate.Num()!=Links.Num() || Result.HarmfulLiquid.Num()!=Links.Num())
    { Error=TEXT("Navigation fit changed before reachability refresh"); return false; }
    TArray<uint32> Snapshot;
    if (!CaptureReachabilityState(Server,Snapshot,Error)) return false;
    if (Result.ReachabilityServer==&Server && Result.ReachabilityTeleports==Teleports && Result.ReachabilityPlatforms==Platforms &&
        Result.ReachabilityNodes==Nodes.Num() &&
        Result.TrapLinks.Num()==Links.Num() && Result.ReachabilitySnapshot==Snapshot) return true;
    TArray<uint8> ClosedDoorWalks,TrapLinks,DeviceLinks;
    ClosedDoorWalks.Init(0,Links.Num()); TrapLinks.Init(0,Links.Num()); DeviceLinks.Init(0,Links.Num());
    const FVector Height(0,0,24),Mins(-16,-16,-24),Maxs(16,16,32);
    auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    // A door opens when something fires it. Like id's LinkDoors, join
    // touching doors into groups that open together. A group with no name,
    // health or key gets a field around it that opens it from any side. A
    // named group is fired by whatever targets one of its names; a
    // trigger_multiple, or a trigger_once for a door that then stays open,
    // opens it for a walk only if the walk touches the trigger before it
    // reaches the door. Buttons, counters, shots and keys need more than a walk.
    struct FClosedDoor { FBox Bounds=FBox(ForceInit); TArray<FDoorOpener> Openers; };
    TArray<FClosedDoor> ClosedDoors;
    FQuakeCDefinition Class,Name,Target,Solid,Touch,Wait,Flags,Health,Items,EntityMins,EntityMaxs,MoveDir,Min,Max;
    FQuakeCDefinition Use,State,Origin,Pos1,Pos2,Velocity,Think,NextThink,LocalTime,KillTarget,Owner,TriggerField;
    if (Program.FindField(TEXT("classname"),Class) && Program.FindField(TEXT("targetname"),Name) && Program.FindField(TEXT("target"),Target) &&
        Program.FindField(TEXT("solid"),Solid) && Program.FindField(TEXT("touch"),Touch) && Program.FindField(TEXT("wait"),Wait) &&
        Program.FindField(TEXT("spawnflags"),Flags) && Program.FindField(TEXT("health"),Health) && Program.FindField(TEXT("items"),Items) &&
        Program.FindField(TEXT("mins"),EntityMins) && Program.FindField(TEXT("maxs"),EntityMaxs) && Program.FindField(TEXT("movedir"),MoveDir) &&
        Program.FindField(TEXT("absmin"),Min) && Program.FindField(TEXT("absmax"),Max) &&
        Program.FindField(TEXT("use"),Use) && Program.FindField(TEXT("state"),State) && Program.FindField(TEXT("origin"),Origin) &&
        Program.FindField(TEXT("pos1"),Pos1) && Program.FindField(TEXT("pos2"),Pos2) && Program.FindField(TEXT("velocity"),Velocity) &&
        Program.FindField(TEXT("think"),Think) && Program.FindField(TEXT("nextthink"),NextThink) &&
        Program.FindField(TEXT("ltime"),LocalTime) && Program.FindField(TEXT("killtarget"),KillTarget) &&
        Program.FindField(TEXT("owner"),Owner) && Program.FindField(TEXT("trigger_field"),TriggerField))
    {
        auto Float=[&](int32 E,const FQuakeCDefinition& Field,float& Out) {
            uint32 Word=0; if (!Host.ReadEntityField(E,Field.Offset,1,&Word,Error)) return false;
            FMemory::Memcpy(&Out,&Word,sizeof(Out)); return FMath::IsFinite(Out); };
        auto Vector=[&](int32 E,const FQuakeCDefinition& Field,FVector& Out) {
            uint32 Words[3]; float V[3]; if (!Host.ReadEntityField(E,Field.Offset,3,Words,Error)) return false;
            FMemory::Memcpy(V,Words,sizeof(V)); Out=FVector(V[0],V[1],V[2]); return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt; };
        auto Text=[&](int32 E,const FQuakeCDefinition& Field,FString& Out) {
            uint32 Word=0; if (!Host.ReadEntityField(E,Field.Offset,1,&Word,Error)) return false;
            Out=Word<=MAX_int32 ? Server.GetRuntime().GetString(static_cast<int32>(Word)) : FString(); return true; };
        struct FEntity
        {
            FString Name,Target,KillTarget; bool bOnce=false;
            float Solidity=0,Wait=0,Flags=0,Health=0,Items=0,State=0,NextThink=0,LocalTime=0; uint32 Touch=0,Use=0,Think=0;
            FVector Mins=FVector::ZeroVector,Maxs=FVector::ZeroVector,MoveDir=FVector::ZeroVector; FBox Bounds=FBox(ForceInit);
            FVector Origin=FVector::ZeroVector,Pos1=FVector::ZeroVector,Pos2=FVector::ZeroVector,Velocity=FVector::ZeroVector;
            int32 Entity=0,Master=0; bool bLinked=false,bAwaitingLink=false; int8 SafeOpener=-1;
        };
        TArray<FEntity> Doors,Triggers;
        for (int32 E=Server.GetMaxClients()+1; E<Host.GetEntityCount(); ++E)
        {
            FString Classname; if (!Host.IsAlive(E)) continue;
            if (!Text(E,Class,Classname)) return false;
            const bool bDoor=QuakeBotDevices::IsDoor(Classname),bOnce=Classname==TEXT("trigger_once");
            if (!bDoor && !bOnce && Classname!=TEXT("trigger_multiple")) continue;
            FEntity Entry; Entry.Entity=E; Entry.bOnce=bOnce; FVector Low,High;
            if (!Text(E,Name,Entry.Name) || !Text(E,Target,Entry.Target) || !Float(E,Solid,Entry.Solidity) || !Float(E,Wait,Entry.Wait) ||
                !Float(E,Flags,Entry.Flags) || !Float(E,Health,Entry.Health) || !Float(E,Items,Entry.Items) ||
                !Vector(E,EntityMins,Entry.Mins) || !Vector(E,EntityMaxs,Entry.Maxs) || !Vector(E,MoveDir,Entry.MoveDir) ||
                !Vector(E,Min,Low) || !Vector(E,Max,High) || !Host.ReadEntityField(E,Touch.Offset,1,&Entry.Touch,Error) ||
                !Host.ReadEntityField(E,Use.Offset,1,&Entry.Use,Error) || !Host.ReadEntityField(E,Think.Offset,1,&Entry.Think,Error) ||
                !Text(E,KillTarget,Entry.KillTarget) || !Float(E,State,Entry.State) || !Float(E,NextThink,Entry.NextThink) ||
                !Float(E,LocalTime,Entry.LocalTime) || !Vector(E,Origin,Entry.Origin) || !Vector(E,Pos1,Entry.Pos1) ||
                !Vector(E,Pos2,Entry.Pos2) || !Vector(E,Velocity,Entry.Velocity)) return false;
            if (bDoor)
            {
                uint32 OwnerWord=0;
                if (!FQuakeBotButtons::ResolveDoorOwner(Server,E,Entry.Master,Entry.bLinked,Error) ||
                    !Host.ReadEntityField(E,Owner.Offset,1,&OwnerWord,Error)) return false;
                Entry.bAwaitingLink=!Entry.bLinked && OwnerWord==0 && Entry.Think>0 && Entry.Think<=MAX_int32 &&
                    Program.GetFunctionName(static_cast<int32>(Entry.Think))==TEXT("LinkDoors") && Entry.NextThink>Entry.LocalTime;
            }
            Entry.Bounds=FBox(Low,High); (bDoor ? Doors : Triggers).Add(MoveTemp(Entry));
        }
        // Use the actual validated ring once LinkDoors has run. Only during
        // its pending spawn callback predict the original geometry grouping.
        TArray<int32> Group; Group.Init(INDEX_NONE,Doors.Num());
        for (int32 First=0; First<Doors.Num(); ++First)
        {
            if (Group[First]!=INDEX_NONE) continue;
            if (Doors[First].bLinked)
            {
                const int32 Master=Doors.IndexOfByPredicate([&](const FEntity& Door) { return Door.Entity==Doors[First].Master; });
                if (Master!=INDEX_NONE)
                {
                    for (int32 Member=0; Member<Doors.Num(); ++Member)
                        if (Doors[Member].bLinked && Doors[Member].Master==Doors[First].Master) Group[Member]=Master;
                    continue;
                }
            }
            Group[First]=First; if (static_cast<int32>(Doors[First].Flags)&4) continue;
            if (!Doors[First].bAwaitingLink) continue;
            for (int32 Last=First,Next=First+1; Next<Doors.Num(); ++Next)
            {
                const FEntity &P=Doors[Last],&Q=Doors[Next];
                if (!Q.bAwaitingLink || Group[Next]!=INDEX_NONE || P.Mins.X>Q.Maxs.X || P.Mins.Y>Q.Maxs.Y || P.Mins.Z>Q.Maxs.Z ||
                    P.Maxs.X<Q.Mins.X || P.Maxs.Y<Q.Mins.Y || P.Maxs.Z<Q.Mins.Z) continue;
                Group[Next]=First; Last=Next;
            }
        }
        for (int32 First=0; First<Doors.Num(); ++First)
        {
            if (Group[First]!=First) continue;
            TArray<FString> Names; bool bShot=false,bStock=true,bPlainGroup=true;
            for (int32 Member=0; Member<Doors.Num(); ++Member)
                if (Group[Member]==First)
                {
                    if (!Doors[Member].Name.IsEmpty()) Names.AddUnique(Doors[Member].Name);
                    bShot|=Doors[Member].Health!=0.f;
                    bStock&=(Doors[Member].bLinked || Doors[Member].bAwaitingLink) && Doors[Member].Use>0 && Doors[Member].Use<=MAX_int32 &&
                        Program.GetFunctionName(static_cast<int32>(Doors[Member].Use))==TEXT("door_use");
                    bPlainGroup&=Doors[Member].Target.IsEmpty() && Doors[Member].KillTarget.IsEmpty() &&
                        (static_cast<int32>(Doors[Member].Flags)&33)==0;
                }
            // LinkDoors returns before spawning a touch field for a door
            // marked DONT_LINK. Otherwise the first door's key, the
            // group's names and health decide whether it gets a field.
            const bool bDontLink=(static_cast<int32>(Doors[First].Flags)&4)!=0;
            const bool bAutomatic=bStock && !bDontLink && Names.IsEmpty() && !bShot && Doors[First].Items==0.f;
            // Before the spawn callback runs, retain its verified stock
            // contract. Afterwards require the field that really exists.
            if (bAutomatic && Doors[First].bAwaitingLink && bPlainGroup) continue;
            FDoorOpener AutomaticOpener; bool bHasAutomatic=false;
            if (bAutomatic && Doors[First].bLinked)
            {
                uint32 Field=0;
                if (!Host.ReadEntityField(Doors[First].Entity,TriggerField.Offset,1,&Field,Error)) return false;
                if (Field>static_cast<uint32>(Server.GetMaxClients()) && Field<static_cast<uint32>(Host.GetEntityCount()) && Host.IsAlive(static_cast<int32>(Field)))
                {
                    uint32 FieldTouch=0,FieldOwner=0; float Solidity=0; FVector Low,High;
                    if (!Host.ReadEntityField(Field,Touch.Offset,1,&FieldTouch,Error) || !Host.ReadEntityField(Field,Owner.Offset,1,&FieldOwner,Error) ||
                        !Float(Field,Solid,Solidity) || !Vector(Field,Min,Low) || !Vector(Field,Max,High)) return false;
                    bHasAutomatic=Solidity==1.f && FieldOwner==static_cast<uint32>(Doors[First].Entity) && FieldTouch>0 && FieldTouch<=MAX_int32 &&
                        Program.GetFunctionName(static_cast<int32>(FieldTouch))==TEXT("door_trigger_touch");
                    if (bHasAutomatic && !FQuakeBotButtons::IsSafeWalkingTrigger(Server,static_cast<int32>(Field),bHasAutomatic,Error)) return false;
                    AutomaticOpener.Bounds=FBox(Low,High);
                }
            }
            for (int32 Member=0; Member<Doors.Num(); ++Member)
            {
                const FEntity& Door=Doors[Member]; const int32 DoorFlags=static_cast<int32>(Door.Flags);
                if (Group[Member]!=First || Door.Solidity!=4.f) continue;
                // A one-shot trigger keeps open only a door that stays open: wait -1 or toggle (32).
                const bool bStaysOpen=Door.Wait==-1.f || (DoorFlags&32);
                // START_OPEN reverses the track; its spawn flag does not
                // promise the passage stays open after a switch fires it.
                const bool bStartsOpen=(DoorFlags&1)!=0;
                const bool bToggle=(static_cast<int32>(Doors[First].Flags)&32)!=0;
                const bool bToggleDown=Doors[First].State==0.f || Doors[First].State==2.f;
                const bool bActionOpens=bStartsOpen ? bToggle && bToggleDown : !bToggle || !bToggleDown;
                const FVector OpenOrigin=bStartsOpen ? Door.Pos1 : Door.Pos2;
                const FVector ClosedOrigin=bStartsOpen ? Door.Pos2 : Door.Pos1;
                const bool bAtOpenEnd=Door.State==(bStartsOpen ? 1.f : 0.f) && Door.Origin.Equals(OpenOrigin,.01) && Door.Velocity.IsNearlyZero(.01);
                const bool bScheduled=Door.Think!=0 && Door.NextThink>Door.LocalTime;
                const bool bStableOpen=bStock && bAtOpenEnd && !bScheduled && (bStartsOpen || bStaysOpen);
                FClosedDoor& Closed=ClosedDoors.AddDefaulted_GetRef(); Closed.Bounds=Door.Bounds;
                if (bHasAutomatic && !bStartsOpen && !bToggle) Closed.Openers.Add(AutomaticOpener);
                if (bStock && !bStableOpen)
                {
                    // A temporarily open button/key door is not proof of a
                    // return route: it may close after a one-way entry. Keep
                    // its closed pose as well as the current moving brush.
                    Closed.Bounds+=Door.Bounds.Min+ClosedOrigin-Door.Origin;
                    Closed.Bounds+=Door.Bounds.Max+ClosedOrigin-Door.Origin;
                }
                for (FEntity& Trigger : Triggers)
                    // START_OPEN reverses the meaning of door_use. Repeated
                    // toggle triggers can undo their own opening, so only a
                    // one-shot with the correct current action counts.
                    if (bStock && bActionOpens && (!bToggle || Trigger.bOnce) && (!Trigger.bOnce || bStaysOpen) &&
                        Trigger.Solidity==1.f && Trigger.KillTarget.IsEmpty() &&
                        Trigger.Touch>0 && Trigger.Touch<=MAX_int32 && Program.GetFunctionName(static_cast<int32>(Trigger.Touch))==TEXT("multi_touch") &&
                        Names.Contains(Trigger.Target))
                    {
                        if (Trigger.SafeOpener<0)
                        {
                            bool bSafe=false;
                            if (!FQuakeBotButtons::IsSafeWalkingTrigger(Server,Trigger.Entity,bSafe,Error)) return false;
                            Trigger.SafeOpener=bSafe ? 1 : 0;
                        }
                        if (Trigger.SafeOpener) Closed.Openers.Add({Trigger.Bounds,Trigger.MoveDir});
                    }
            }
        }
    }
    for (int32 From=0; From<Nodes.Num(); ++From)
        for (int32 Edge=Nodes[From].FirstLink; Edge<Nodes[From].FirstLink+Nodes[From].LinkCount; ++Edge)
        {
            if (Links[Edge].Type!=0) continue;
            const FVector A=Nodes[From].Origin,B=Nodes[Links[Edge].Target].Origin;
            FBox Way(ForceInit); Way+=A+Height+Mins; Way+=A+Height+Maxs; Way+=B+Height+Mins; Way+=B+Height+Maxs;
            ClosedDoorWalks[Edge]=ClosedDoors.ContainsByPredicate([&](const FClosedDoor& Door) {
                return Way.Intersect(Door.Bounds) && !IsDoorOpenedOnTheWay(A,B,Door.Bounds,Door.Openers); });
        }
    // A teleport or lift counts only once matched to a live trigger or
    // plat, exactly as the roster will match it.
    FQuakeBotTeleports InitialTeleports; FQuakeBotPlatforms InitialPlatforms;
    if ((!Teleports && !InitialTeleports.Build(*this,Server,Error)) || (!Platforms && !InitialPlatforms.Build(*this,Server,Error))) return false;
    const auto& LiveTeleports=Teleports ? *Teleports : InitialTeleports;
    const auto& LivePlatforms=Platforms ? *Platforms : InitialPlatforms;
    for (int32 Edge=0; Edge<Links.Num(); ++Edge)
    {
        if (Links[Edge].Type==2) { FVector Entry; DeviceLinks[Edge]=LiveTeleports.GetEntry(Edge,Entry); }
        else if (Links[Edge].Type==6)
        {
            int32 Platform=0; FBox Deck;
            DeviceLinks[Edge]=!Result.HarmfulLiquid[Edge] && LivePlatforms.GetPlatform(Edge,Platform,Deck);
        }
    }
    if (Result.ReachabilityServer==&Server && Result.ReachabilityNodes==Nodes.Num() &&
        Result.ClosedDoorWalks==ClosedDoorWalks && Result.ReachabilityDevices==DeviceLinks)
    {
        Result.ReachabilitySnapshot=MoveTemp(Snapshot);
        Result.ReachabilityTeleports=Teleports; Result.ReachabilityPlatforms=Platforms;
        return true;
    }
    // With bReturn, whether a link is a way back; otherwise whether the
    // planner may take it. Only the first excludes closed doors: a walk
    // through one is no way back, but a route can still go through it.
    auto Admitted=[&](int32 From,int32 Edge,bool bReturn) {
        const FLink& Link=Links[Edge];
        if (!Result.NodeClear[From] || !Result.NodeClear[Link.Target]) return false;
        switch (Link.Type)
        {
        case 0:
            if (Result.SecretDoors[Edge].Entity>0) return true;
            if (!Result.WalkLinkClear[Edge] && !Result.TolerantWalkCandidate[Edge]) return false;
            return !bReturn || !ClosedDoorWalks[Edge];
        case 1: case 5: case 8:
            // Not every bot can double jump, and none is sure to.
            return Result.JumpLinkCandidate[Edge]!=0 && !(bReturn && Result.SimulatedJumps.IsValidIndex(Edge) && Result.SimulatedJumps[Edge].bDouble);
        case 2: return DeviceLinks[Edge]!=0;
        case 3: return Result.DropLinkCandidate[Edge]!=0;
        case 6: return DeviceLinks[Edge]!=0;
        case 7: return Result.TrainLinks.IsValidIndex(Edge) && Result.TrainLinks[Edge].Entity>0;
        default: return false;
        }
    };
    const int32 Count=Nodes.Num();
    TArray<TArray<int32>> Forward,Backward; Forward.SetNum(Count); Backward.SetNum(Count);
    for (int32 From=0; From<Count; ++From)
        for (int32 I=0; I<Nodes[From].LinkCount; ++I)
        {
            const int32 Edge=Nodes[From].FirstLink+I;
            if (Admitted(From,Edge,true)) { Forward[From].Add(Links[Edge].Target); Backward[Links[Edge].Target].Add(From); }
        }
    // Kosaraju: finishing order on the forward graph, then components on the reverse.
    TArray<int32> Order; Order.Reserve(Count); TArray<uint8> Seen; Seen.Init(0,Count);
    for (int32 Root=0; Root<Count; ++Root)
    {
        if (Seen[Root]) continue;
        TArray<TPair<int32,int32>> Stack; Stack.Emplace(Root,0); Seen[Root]=1;
        while (!Stack.IsEmpty())
        {
            auto& Top=Stack.Last();
            if (Top.Value<Forward[Top.Key].Num())
            {
                const int32 Next=Forward[Top.Key][Top.Value++];
                if (!Seen[Next]) { Seen[Next]=1; Stack.Emplace(Next,0); }
            }
            else { Order.Add(Top.Key); Stack.Pop(); }
        }
    }
    TArray<int32> Component; Component.Init(INDEX_NONE,Count); TArray<int32> Sizes;
    for (int32 I=Order.Num()-1; I>=0; --I)
    {
        if (Component[Order[I]]!=INDEX_NONE) continue;
        const int32 Id=Sizes.Add(0); TArray<int32> Stack{Order[I]}; Component[Order[I]]=Id;
        while (!Stack.IsEmpty())
        {
            const int32 Node=Stack.Pop(); ++Sizes[Id];
            for (int32 Prev : Backward[Node]) if (Component[Prev]==INDEX_NONE) { Component[Prev]=Id; Stack.Add(Prev); }
        }
    }
    int32 Main=INDEX_NONE;
    for (int32 Id=0; Id<Sizes.Num(); ++Id) if (Main==INDEX_NONE || Sizes[Id]>Sizes[Main]) Main=Id;
    TArray<uint8> CanReturn; CanReturn.Init(0,Count); TArray<int32> Stack;
    for (int32 Node=0; Node<Count; ++Node) if (Component[Node]==Main) { CanReturn[Node]=1; Stack.Add(Node); }
    while (!Stack.IsEmpty())
    {
        const int32 Node=Stack.Pop();
        for (int32 Prev : Backward[Node]) if (!CanReturn[Prev]) { CanReturn[Prev]=1; Stack.Add(Prev); }
    }
    for (int32 From=0; From<Count; ++From)
        for (int32 I=0; I<Nodes[From].LinkCount; ++I)
        {
            const int32 Edge=Nodes[From].FirstLink+I;
            if (CanReturn[From] && !CanReturn[Links[Edge].Target] && Admitted(From,Edge,false)) TrapLinks[Edge]=1;
        }
    if (Result.ClosedDoorWalks!=ClosedDoorWalks || Result.TrapLinks!=TrapLinks || Result.ReachabilityDevices!=DeviceLinks || !Result.ReachabilityServer)
        ++Result.ReachabilityRevision;
    Result.ClosedDoorWalks=MoveTemp(ClosedDoorWalks); Result.TrapLinks=MoveTemp(TrapLinks);
    Result.ReachabilityDevices=MoveTemp(DeviceLinks); Result.ReachabilitySnapshot=MoveTemp(Snapshot);
    Result.ReachabilityNodes=Nodes.Num(); Result.ReachabilityServer=&Server;
    Result.ReachabilityTeleports=Teleports; Result.ReachabilityPlatforms=Platforms;
    return true;
}
