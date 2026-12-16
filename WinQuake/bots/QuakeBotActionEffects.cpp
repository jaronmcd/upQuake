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
#include "QuakeBotActionEffects.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotButtons.h"
#include "QuakeCServer.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
    using FEffects=FQuakeBotActionEffects;
    using FContract=FEffects::FContract;
    using EKind=FEffects::EKind;
    bool Word(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,uint32& Out,FString& Error)
    {
        FQuakeCDefinition Field;
        return Server.GetProgram().FindField(Name,Field) && Server.GetHost().ReadEntityField(Entity,Field.Offset,1,&Out,Error);
    }
    bool Number(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float& Out,FString& Error)
    {
        uint32 Value=0; if (!Word(Server,Entity,Name,Value,Error)) return false;
        FMemory::Memcpy(&Out,&Value,sizeof(Out)); return FMath::IsFinite(Out);
    }
    bool Text(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FString& Out,FString& Error)
    {
        uint32 Value=0; if (!Word(Server,Entity,Name,Value,Error) || Value>MAX_int32) return false;
        Out=Server.GetRuntime().GetString(static_cast<int32>(Value)); return true;
    }
    bool Vector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]; float Values[3];
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values)); Out=FVector(Values[0],Values[1],Values[2]);
        return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
    }
    bool Callback(FQuakeCServer& Server,uint32 Function,const TCHAR* Name)
    {
        const int32 Expected=Server.GetProgram().FindFunction(Name);
        return Expected>0 && Function==static_cast<uint32>(Expected);
    }
    bool Read(FQuakeCServer& Server,int32 Entity,FContract& Out,FString& Kill,FString& Error)
    {
        Out.Id={Entity,Server.GetHost().GetEntityGeneration(Entity)}; FVector Min,Max;
        return Text(Server,Entity,TEXT("classname"),Out.Class,Error) && Text(Server,Entity,TEXT("target"),Out.Target,Error) &&
            Text(Server,Entity,TEXT("targetname"),Out.Name,Error) && Text(Server,Entity,TEXT("killtarget"),Kill,Error) &&
            Text(Server,Entity,TEXT("model"),Out.Model,Error) && Word(Server,Entity,TEXT("use"),Out.Use,Error) &&
            Word(Server,Entity,TEXT("touch"),Out.Touch,Error) && Word(Server,Entity,TEXT("owner"),Out.Owner,Error) &&
            Word(Server,Entity,TEXT("enemy"),Out.Enemy,Error) && Word(Server,Entity,TEXT("think"),Out.Think,Error) && Word(Server,Entity,TEXT("think1"),Out.MoveDone,Error) &&
            Word(Server,Entity,TEXT("blocked"),Out.Blocked,Error) && Number(Server,Entity,TEXT("movetype"),Out.MoveType,Error) &&
            Number(Server,Entity,TEXT("solid"),Out.Solid,Error) && Number(Server,Entity,TEXT("spawnflags"),Out.Flags,Error) &&
            Number(Server,Entity,TEXT("wait"),Out.Wait,Error) && Number(Server,Entity,TEXT("delay"),Out.Delay,Error) &&
            Number(Server,Entity,TEXT("count"),Out.Count,Error) && Number(Server,Entity,TEXT("state"),Out.State,Error) &&
            Number(Server,Entity,TEXT("speed"),Out.Speed,Error) && Number(Server,Entity,TEXT("nextthink"),Out.NextThink,Error) &&
            Number(Server,Entity,TEXT("ltime"),Out.LocalTime,Error) && Number(Server,Entity,TEXT("style"),Out.Style,Error) && Vector(Server,Entity,TEXT("finaldest"),Out.FinalDest,Error) &&
            Vector(Server,Entity,TEXT("origin"),Out.Origin,Error) && Vector(Server,Entity,TEXT("pos1"),Out.Pos1,Error) &&
            Vector(Server,Entity,TEXT("pos2"),Out.Pos2,Error) && Vector(Server,Entity,TEXT("movedir"),Out.MoveDir,Error) &&
            Vector(Server,Entity,TEXT("velocity"),Out.Velocity,Error) && Vector(Server,Entity,TEXT("absmin"),Min,Error) &&
            Vector(Server,Entity,TEXT("absmax"),Max,Error) && ((Out.Bounds=FBox(Min,Max)),Min.X<=Max.X && Min.Y<=Max.Y && Min.Z<=Max.Z);
    }
    bool OnTrack(const FContract& Before,const FContract& Now)
    {
        const FVector Delta=Before.Pos2-Before.Pos1; const double Length=Delta.SizeSquared();
        const double Along=Length>1.e-8 ? FVector::DotProduct(Now.Origin-Before.Pos1,Delta)/Length : 0.0;
        return Along>=-.001 && Along<=1.001 && Now.Origin.Equals(Before.Pos1+Delta*Along,.25) &&
            Now.Bounds.Min.Equals(Before.Bounds.Min+Now.Origin-Before.Origin,.25) &&
            Now.Bounds.Max.Equals(Before.Bounds.Max+Now.Origin-Before.Origin,.25);
    }
    bool Scheduler(FQuakeCServer& Server,const FContract& Contract,const FContract& Now,bool bCommitted)
    {
        if (Now.MoveDone!=0)
        {
            const bool Button=Contract.Kind==EKind::Button && (Callback(Server,Now.MoveDone,TEXT("button_wait")) || Callback(Server,Now.MoveDone,TEXT("button_done")));
            const bool Door=Contract.Kind==EKind::Door && (Callback(Server,Now.MoveDone,TEXT("door_hit_top")) || Callback(Server,Now.MoveDone,TEXT("door_hit_bottom")));
            const bool Platform=Contract.Kind==EKind::Platform && (Callback(Server,Now.MoveDone,TEXT("plat_hit_top")) || Callback(Server,Now.MoveDone,TEXT("plat_hit_bottom")));
            if (!Button && !Door && !Platform) return false;
        }
        const bool Mover=Contract.Kind==EKind::Button || Contract.Kind==EKind::Door || Contract.Kind==EKind::Platform;
        if (Mover)
        {
            const bool ScheduledMove=Callback(Server,Now.Think,TEXT("SUB_CalcMoveDone")) && Now.NextThink>Now.LocalTime;
            if (ScheduledMove)
            {
                const bool Up=Contract.Kind==EKind::Button ? Callback(Server,Now.MoveDone,TEXT("button_wait")) :
                    Contract.Kind==EKind::Door ? Callback(Server,Now.MoveDone,TEXT("door_hit_top")) : Callback(Server,Now.MoveDone,TEXT("plat_hit_top"));
                const bool Down=Contract.Kind==EKind::Button ? Callback(Server,Now.MoveDone,TEXT("button_done")) :
                    Contract.Kind==EKind::Door ? Callback(Server,Now.MoveDone,TEXT("door_hit_bottom")) : Callback(Server,Now.MoveDone,TEXT("plat_hit_bottom"));
                if ((!Up && !Down) || Now.State!=(Up ? 2.f : 3.f)) return false;
                const bool ToSecond=Contract.Kind==EKind::Platform ? Down : Up;
                const FVector Destination=ToSecond ? Now.Pos2 : Now.Pos1;
                if (!Now.FinalDest.Equals(Destination,.01)) return false;
                const FVector Direction=(ToSecond ? Now.Pos2-Now.Pos1 : Now.Pos1-Now.Pos2).GetSafeNormal();
                const double Along=FVector::DotProduct(Now.Velocity,Direction),Tolerance=FMath::Max(.01,double(Now.Speed)*.001);
                // Stock short moves wait 0.1 seconds with zero velocity, then
                // snap to finaldest. Longer moves follow this exact track.
                if (Now.Speed<=0 || Along< -Tolerance || Now.Velocity.Size()>Now.Speed+Tolerance ||
                    (Now.Velocity-Direction*Along).Size()>Tolerance) return false;
            }
            else if (!Now.Velocity.IsNearlyZero(.001)) return false;
        }
        if (Now.Think==0 || Callback(Server,Now.Think,TEXT("SUB_Null"))) return true;
        switch (Contract.Kind)
        {
        case EKind::Button:
            return Callback(Server,Now.Think,TEXT("SUB_CalcMoveDone")) || Callback(Server,Now.Think,TEXT("button_return"));
        case EKind::Door:
            // The native pusher clears nextthink before LinkDoors runs; the
            // stock setup callback remains in think after linking completes.
            return Callback(Server,Now.Think,TEXT("SUB_CalcMoveDone")) || Callback(Server,Now.Think,TEXT("door_go_down")) ||
                (Now.NextThink==0.f && Callback(Server,Now.Think,TEXT("LinkDoors")));
        case EKind::Platform:
            return Callback(Server,Now.Think,TEXT("SUB_CalcMoveDone")) || Callback(Server,Now.Think,TEXT("plat_go_down"));
        case EKind::Once: case EKind::Counter:
            return bCommitted && Contract.bExpectedRemoval && Callback(Server,Now.Think,TEXT("SUB_Remove"));
        case EKind::Multiple:
            return Callback(Server,Now.Think,TEXT("multi_wait"));
        default: return false;
        }
    }
}

bool FQuakeBotActionEffects::Capture(FQuakeCServer& Server,int32 Source,int32 DesiredDevice,int32 Client,
    FPlan& Out,bool& bSupported,FString& Error)
{
    Error.Reset(); Out=FPlan(); bSupported=false; auto& Host=Server.GetHost();
    if (Source<=Server.GetMaxClients() || !Host.IsAlive(Source) || Client<=0 || Client>Server.GetMaxClients() || !Host.IsAlive(Client)) return true;
    // Unknown programs fail closed before any partial interpretation.
    for (const TCHAR* Name : {TEXT("classname"),TEXT("target"),TEXT("targetname"),TEXT("killtarget"),TEXT("model"),TEXT("use"),TEXT("touch"),
        TEXT("owner"),TEXT("enemy"),TEXT("think"),TEXT("think1"),TEXT("blocked"),TEXT("movetype"),TEXT("solid"),TEXT("spawnflags"),TEXT("wait"),TEXT("delay"),TEXT("count"),TEXT("state"),
        TEXT("speed"),TEXT("nextthink"),TEXT("ltime"),TEXT("style"),TEXT("finaldest"),TEXT("origin"),TEXT("pos1"),TEXT("pos2"),TEXT("movedir"),TEXT("velocity"),TEXT("absmin"),TEXT("absmax")})
    { FQuakeCDefinition Field; if (!Server.GetProgram().FindField(Name,Field)) return true; }
    FPlan Plan; Plan.Server=&Server; Plan.Source={Source,Host.GetEntityGeneration(Source)};
    Plan.Client={Client,Host.GetEntityGeneration(Client)}; Plan.DesiredDevice=DesiredDevice;
    TMap<FString,TArray<FIdentity>> Names;
    for (int32 Entity=1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FString Name; if (!Text(Server,Entity,TEXT("targetname"),Name,Error)) return false;
        if (!Name.IsEmpty()) Names.FindOrAdd(Name).Add({Entity,Host.GetEntityGeneration(Entity)});
    }
    bool Rejected=false; int32 Deliveries=0,Terminals=0,Dispatches=0;
    TSet<int32> Visited,Stack; TMap<int32,TPair<bool,int32>> DoorGroups;
    TFunction<bool(int32,int32,bool,int32)> Visit;
    TFunction<bool(const FContract&,int32,bool)> Targets;
    Targets=[&](const FContract& Contract,int32 Depth,bool Active)->bool {
        if (Contract.Target.IsEmpty()) return true;
        if (!Plan.Recipients.ContainsByPredicate([&](const FRecipients& R) { return R.Name==Contract.Target; }))
        {
            FRecipients Recipients; Recipients.Name=Contract.Target;
            if (const auto* Matches=Names.Find(Contract.Target)) Recipients.Entities=*Matches;
            Plan.Recipients.Add(MoveTemp(Recipients));
        }
        const auto* Matches=Names.Find(Contract.Target); if (!Matches) return true;
        const int32 Dispatch=++Dispatches;
        for (const FIdentity& Id : *Matches)
        {
            if (++Deliveries>128) { Rejected=true; return true; }
            if (!Visit(Id.Entity,Depth+1,Active,Dispatch)) return false;
            if (Rejected) return true;
        }
        return true;
    };
    Visit=[&](int32 Entity,int32 Depth,bool Active,int32 Dispatch)->bool {
        if (Depth>8 || Entity<=Server.GetMaxClients() || Plan.Contracts.Num()>=64 || Stack.Contains(Entity)) { Rejected=true; return true; }
        FContract Contract; FString Kill;
        if (!Read(Server,Entity,Contract,Kill,Error)) return false;
        if (!Kill.IsEmpty() || Contract.Delay<0.f || Contract.Delay>10.f || Contract.Flags<0.f || Contract.Flags>=16777216.f ||
            Contract.Flags!=FMath::FloorToFloat(Contract.Flags)) { Rejected=true; return true; }
        const bool Root=Entity==Source;
        if (QuakeBotDevices::IsDoor(Contract.Class))
        {
            int32 Master=0; bool Linked=false;
            if (!FQuakeBotButtons::ResolveDoorOwner(Server,Entity,Master,Linked,Error)) return false;
            if (Root || !Linked || Stack.Contains(Master)) { Rejected=true; return true; }
            // Multiple named leaves in one synchronous target dispatch are
            // idempotent. Separate branches may deliver after the door has
            // closed again, so do not deduplicate those later activations.
            if (const auto* Previous=DoorGroups.Find(Master))
            { Rejected|=Previous->Key!=Active || Previous->Value!=Dispatch; return true; }
            DoorGroups.Add(Master,TPair<bool,int32>(Active,Dispatch)); Stack.Add(Master);
            TArray<FContract> Leaves; int32 Leaf=Master;
            for (int32 I=0; I<32; ++I)
            {
                FContract Door; FString DoorKill;
                if (!Read(Server,Leaf,Door,DoorKill,Error)) return false;
                if (!DoorKill.IsEmpty() || Door.MoveType!=7.f || !Callback(Server,Door.Blocked,TEXT("door_blocked")) ||
                    Door.Delay<0 || Door.Delay>10 || Door.Flags<0 || Door.Flags>=16777216.f ||
                    Door.Flags!=FMath::FloorToFloat(Door.Flags) || (static_cast<int32>(Door.Flags)&32)!=0 || Door.Speed<=0 || FVector::Distance(Door.Pos1,Door.Pos2)/Door.Speed>10.0 ||
                    Door.State<0 || Door.State>3 || Door.State!=FMath::FloorToFloat(Door.State) || Plan.Contracts.Num()+Leaves.Num()>=64)
                { Rejected=true; return true; }
                // START_OPEN swaps native pos1/pos2 at spawn. An intentional
                // action still follows the same callbacks and complete sweep;
                // this contract does not make the doorway an ordinary route.
                Door.Kind=EKind::Door; Door.bExpectedActivation=Active;
                if (!Scheduler(Server,Door,Door,false)) { Rejected=true; return true; }
                FBox Sweep=Door.Bounds; Sweep+=Door.Bounds.Min+Door.Pos1-Door.Origin; Sweep+=Door.Bounds.Max+Door.Pos1-Door.Origin;
                Sweep+=Door.Bounds.Min+Door.Pos2-Door.Origin; Sweep+=Door.Bounds.Max+Door.Pos2-Door.Origin;
                Plan.MoverSweeps.Add(Sweep); Leaves.Add(Door); Visited.Add(Leaf); ++Terminals;
                if (DesiredDevice==0 || DesiredDevice==Leaf) Plan.bRelevantDesiredDevice=true;
                if (Door.Enemy==static_cast<uint32>(Master)) break;
                Leaf=static_cast<int32>(Door.Enemy);
            }
            Plan.Contracts.Append(Leaves);
            for (const FContract& Door : Leaves)
            {
                Plan.DelayBudget+=Door.Delay;
                if (!Targets(Door,Depth,Active && Door.State!=0.f && Door.State!=2.f)) return false;
                if (Rejected) return true;
            }
            Stack.Remove(Master); return true;
        }
        // Preserve delivery multiplicity: convergent non-door paths are
        // refused instead of silently deduplicating counter inputs.
        if (Visited.Contains(Entity)) { Rejected=true; return true; }
        Visited.Add(Entity); Stack.Add(Entity);
        if (Root && Contract.Class==TEXT("func_button") && Contract.Solid==4.f && Contract.MoveType==7.f &&
            (Contract.Blocked==0 || Callback(Server,Contract.Blocked,TEXT("button_blocked"))) && Callback(Server,Contract.Touch,TEXT("button_touch")) &&
            Callback(Server,Contract.Use,TEXT("button_use")) && Contract.State==1.f && Contract.Velocity.IsNearlyZero(.01) &&
            Contract.Speed>0 && FVector::Distance(Contract.Pos1,Contract.Pos2)/Contract.Speed<=3.0) Contract.Kind=EKind::Button;
        else if ((Contract.Class==TEXT("trigger_once") || Contract.Class==TEXT("trigger_multiple")) &&
            (Root ? Contract.Solid==1.f && Callback(Server,Contract.Touch,TEXT("multi_touch")) : Callback(Server,Contract.Use,TEXT("multi_use"))))
        {
            Contract.Kind=Contract.Class==TEXT("trigger_once") ? EKind::Once : EKind::Multiple;
            if (Contract.NextThink>Server.GetTime()) { Rejected=true; return true; }
            Contract.bExpectedRemoval=Active && Contract.Wait<=0.f;
        }
        else if (!Root && Contract.Class==TEXT("trigger_relay") && Callback(Server,Contract.Use,TEXT("SUB_UseTargets"))) Contract.Kind=EKind::Relay;
        else if (!Root && Contract.Class==TEXT("trigger_counter") && Callback(Server,Contract.Use,TEXT("counter_use")) &&
            Contract.Count>=1.f && Contract.Count<=16.f && Contract.Count==FMath::FloorToFloat(Contract.Count) && Contract.Wait==-1.f)
        { Contract.Kind=EKind::Counter; Contract.bExpectedRemoval=Active && Contract.Count==1.f; }
        else if (!Root && QuakeBotDevices::IsPlat(Contract.Class) && Contract.Solid==4.f && Contract.MoveType==7.f && Callback(Server,Contract.Blocked,TEXT("plat_crush")) &&
            ((Callback(Server,Contract.Use,TEXT("plat_use")) && Contract.State==2.f && Contract.Velocity.IsNearlyZero(.01)) ||
                Callback(Server,Contract.Use,TEXT("SUB_Null"))) && Contract.Speed>0 &&
            FVector::Distance(Contract.Pos1,Contract.Pos2)/Contract.Speed<=10.0 && Contract.Target.IsEmpty() && Contract.Delay==0.f)
        {
            Contract.Kind=EKind::Platform; ++Terminals;
            if (DesiredDevice==0 || DesiredDevice==Entity) Plan.bRelevantDesiredDevice=true;
            FBox Sweep=Contract.Bounds;
            Sweep+=Contract.Bounds.Min+Contract.Pos1-Contract.Origin; Sweep+=Contract.Bounds.Max+Contract.Pos1-Contract.Origin;
            Sweep+=Contract.Bounds.Min+Contract.Pos2-Contract.Origin; Sweep+=Contract.Bounds.Max+Contract.Pos2-Contract.Origin;
            Plan.MoverSweeps.Add(Sweep);
        }
        else if (!Root && Contract.Class==TEXT("light") && Callback(Server,Contract.Use,TEXT("light_use")) &&
            Contract.Solid==0.f && Contract.MoveType==0.f && Contract.Touch==0 && Contract.Blocked==0 &&
            Contract.Target.IsEmpty() && Contract.Delay==0.f && Contract.Velocity.IsNearlyZero(.001) &&
            Contract.Style>=32.f && Contract.Style<64.f && Contract.Style==FMath::FloorToFloat(Contract.Style))
        {
            Contract.Kind=EKind::Light; ++Terminals;
            if (DesiredDevice==0 || DesiredDevice==Entity) Plan.bRelevantDesiredDevice=true;
        }
        else { Rejected=true; return true; }
        if (!Scheduler(Server,Contract,Contract,false)) { Rejected=true; return true; }
        Contract.bExpectedActivation=Active; Plan.Contracts.Add(Contract); Plan.DelayBudget+=Contract.Delay;
        if (Contract.Kind!=EKind::Platform && Contract.Kind!=EKind::Light && !Targets(Contract,Depth,Active && (Contract.Kind!=EKind::Counter || Contract.Count==1.f))) return false;
        Stack.Remove(Entity); return true;
    };
    if (!Visit(Source,0,true,0)) return false;
    if (Rejected || Terminals==0 || !Plan.bRelevantDesiredDevice || Plan.DelayBudget>30.f) return true;
    Out=MoveTemp(Plan); bSupported=true; return true;
}

bool FQuakeBotActionEffects::Observe(FQuakeCServer& Server,const FPlan& Plan,bool bSourceCommitted,FObservation& Out,FString& Error)
{
    Error.Reset(); Out=FObservation(); auto& Host=Server.GetHost();
    const auto Refuse=[&](const TCHAR* Reason,int32 Entity=0) {
        if (FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
            UE_LOG(LogTemp,Display,TEXT("Action effects refused: source=%d desired=%d entity=%d committed=%d reason=%s time=%g"),
                Plan.Source.Entity,Plan.DesiredDevice,Entity,bSourceCommitted,Reason,Server.GetTime());
        return true;
    };
    if (Plan.Server!=&Server || !Host.IsAlive(Plan.Client.Entity) || Host.GetEntityGeneration(Plan.Client.Entity)!=Plan.Client.Generation ||
        Plan.Contracts.IsEmpty()) return Refuse(TEXT("plan or client identity"),Plan.Client.Entity);
    auto ExpectedMissing=[&](const FContract& Contract) { return bSourceCommitted && Contract.bExpectedRemoval &&
        Host.GetEntityGeneration(Contract.Id.Entity)==Contract.Id.Generation && !Host.IsAlive(Contract.Id.Entity); };
    for (FDelayedUse& Delay : Plan.DelayedUses)
    {
        if (Delay.bCompleted) continue;
        if (Host.GetEntityGeneration(Delay.Id.Entity)!=Delay.Id.Generation) return Refuse(TEXT("delay generation"),Delay.Id.Entity);
        if (!Host.IsAlive(Delay.Id.Entity)) { if (Server.GetTime()+.001f<Delay.Due) return Refuse(TEXT("delay removed early"),Delay.Id.Entity); Delay.bCompleted=true; continue; }
        FString Class,Target,Kill; uint32 Think=0,Enemy=0; float Due=0;
        if (!Text(Server,Delay.Id.Entity,TEXT("classname"),Class,Error) || !Text(Server,Delay.Id.Entity,TEXT("target"),Target,Error) ||
            !Text(Server,Delay.Id.Entity,TEXT("killtarget"),Kill,Error) || !Word(Server,Delay.Id.Entity,TEXT("think"),Think,Error) ||
            !Word(Server,Delay.Id.Entity,TEXT("enemy"),Enemy,Error) || !Number(Server,Delay.Id.Entity,TEXT("nextthink"),Due,Error)) return false;
        if (Class!=TEXT("DelayedUse") || Target!=Delay.Target || !Kill.IsEmpty() || !Callback(Server,Think,TEXT("DelayThink")) ||
            Enemy!=static_cast<uint32>(Plan.Client.Entity) || Due!=Delay.Due) return Refuse(TEXT("delay proxy contract"),Delay.Id.Entity);
    }
    TMap<FString,TArray<FIdentity>> CurrentNames;
    for (int32 Entity=1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FString Name; if (!Text(Server,Entity,TEXT("targetname"),Name,Error)) return false;
        if (Plan.Recipients.ContainsByPredicate([&](const FRecipients& R) { return R.Name==Name; }))
            CurrentNames.FindOrAdd(Name).Add({Entity,Host.GetEntityGeneration(Entity)});
        if (!bSourceCommitted) continue;
        FString Class; if (!Text(Server,Entity,TEXT("classname"),Class,Error)) return false;
        if (Class!=TEXT("DelayedUse")) continue;
        FString Target,Kill; uint32 Think=0,Enemy=0; float Due=0;
        if (!Text(Server,Entity,TEXT("target"),Target,Error) || !Text(Server,Entity,TEXT("killtarget"),Kill,Error) ||
            !Word(Server,Entity,TEXT("think"),Think,Error) || !Word(Server,Entity,TEXT("enemy"),Enemy,Error) ||
            !Number(Server,Entity,TEXT("nextthink"),Due,Error)) return false;
        if (Enemy!=static_cast<uint32>(Plan.Client.Entity) ||
            !Plan.Contracts.ContainsByPredicate([&](const FContract& C) { return C.bExpectedActivation && C.Delay>0 && C.Target==Target; })) continue;
        if (!Kill.IsEmpty() || !Callback(Server,Think,TEXT("DelayThink"))) return Refuse(TEXT("new delay callback or killtarget"),Entity);
        if (!Plan.DelayedUses.ContainsByPredicate([&](const FDelayedUse& Old) { return Old.Id.Entity==Entity && Old.Id.Generation==Host.GetEntityGeneration(Entity); }))
        {
            if (Plan.DelayedUses.Num()>=64 || Due<=Server.GetTime() || Due>Server.GetTime()+Plan.DelayBudget+.1f) return Refuse(TEXT("new delay schedule"),Entity);
            Plan.DelayedUses.Add({{Entity,Host.GetEntityGeneration(Entity)},Target,Due});
        }
        Out.bPendingDelay|=Due>0;
    }
    for (const FRecipients& Before : Plan.Recipients)
    {
        const auto* Current=CurrentNames.Find(Before.Name);
        if (Current)
            for (const FIdentity& Id : *Current)
                if (!Before.Entities.ContainsByPredicate([&](const FIdentity& Old) { return Old.Entity==Id.Entity && Old.Generation==Id.Generation; })) return Refuse(TEXT("new target recipient"),Id.Entity);
        for (const FIdentity& Id : Before.Entities)
            if (!Current || !Current->ContainsByPredicate([&](const FIdentity& Now) { return Now.Entity==Id.Entity && Now.Generation==Id.Generation; }))
            {
                const auto* Contract=Plan.Contracts.FindByPredicate([&](const FContract& C) { return C.Id.Entity==Id.Entity && C.Id.Generation==Id.Generation; });
                if (!Contract || !ExpectedMissing(*Contract)) return Refuse(TEXT("missing target recipient"),Id.Entity);
            }
    }
    uint32 DesiredOwner=0;
    if (const auto* Desired=Plan.Contracts.FindByPredicate([&](const FContract& C) { return C.Id.Entity==Plan.DesiredDevice; }))
        if (Desired->Kind==EKind::Door) DesiredOwner=Desired->Owner;
    bool Complete=true,CounterProgress=false,ExpectedTerminal=false,AllActiveSettled=true; int32 Terminals=0;
    for (const FContract& Before : Plan.Contracts)
    {
        if (!Host.IsAlive(Before.Id.Entity))
        {
            if (!ExpectedMissing(Before)) return Refuse(TEXT("unexpected contract removal"),Before.Id.Entity);
            Out.bSourceConsumed|=Before.Id.Entity==Plan.Source.Entity;
            if (Before.Id.Entity==Plan.Source.Entity) Plan.bObservedSourceDelivery=true;
            if (Before.Kind==EKind::Counter) CounterProgress=true;
            continue;
        }
        if (Host.GetEntityGeneration(Before.Id.Entity)!=Before.Id.Generation) return Refuse(TEXT("contract generation"),Before.Id.Entity);
        FContract Now; FString Kill; if (!Read(Server,Before.Id.Entity,Now,Kill,Error)) return false;
        const bool LightActivated=Before.Kind==EKind::Light && bSourceCommitted && Before.bExpectedActivation &&
            Now.Flags==float(static_cast<int32>(Before.Flags)^1);
        if (Now.Class!=Before.Class || Now.Target!=Before.Target || Now.Name!=Before.Name || !Kill.IsEmpty() || Now.Model!=Before.Model ||
            Now.Solid!=Before.Solid || Now.MoveType!=Before.MoveType || Now.Blocked!=Before.Blocked ||
            (Now.Flags!=Before.Flags && !LightActivated) || Now.Style!=Before.Style || Now.Wait!=Before.Wait || Now.Delay!=Before.Delay || Now.Speed!=Before.Speed ||
            !Now.Pos1.Equals(Before.Pos1,.01) || !Now.Pos2.Equals(Before.Pos2,.01) || !Now.MoveDir.Equals(Before.MoveDir,.01) ||
            !Scheduler(Server,Before,Now,bSourceCommitted))
        {
            if (FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
                UE_LOG(LogTemp,Display,TEXT("Action effects attributes: entity=%d kind=%d state=%g count=%g think=%s nextthink=%g expectedRemoval=%d"),
                    Before.Id.Entity,int32(Before.Kind),Now.State,Now.Count,*Server.GetProgram().GetFunctionName(int32(Now.Think)),Now.NextThink,Before.bExpectedRemoval);
            return Refuse(TEXT("static attributes or scheduler"),Before.Id.Entity);
        }
        const bool Spent=bSourceCommitted && Before.bExpectedRemoval && Callback(Server,Now.Touch,TEXT("SUB_Null"));
        if (Now.Touch!=Before.Touch && !Spent) return Refuse(TEXT("touch callback"),Before.Id.Entity);
        if (Now.Use!=Before.Use && !(Before.Kind==EKind::Platform && bSourceCommitted && Callback(Server,Now.Use,TEXT("SUB_Null")))) return Refuse(TEXT("use callback"),Before.Id.Entity);
        Out.bSourceConsumed|=Before.Id.Entity==Plan.Source.Entity && Spent;
        if (Before.Id.Entity==Plan.Source.Entity && bSourceCommitted &&
            (Before.Kind==EKind::Button ? Now.State==0.f : Spent || (Before.Kind==EKind::Multiple && Now.NextThink>Before.NextThink)))
            Plan.bObservedSourceDelivery=true;
        if (Before.Kind==EKind::Counter)
        {
            if (Now.Count<0 || Now.Count>Before.Count || Now.Count!=FMath::FloorToFloat(Now.Count)) return Refuse(TEXT("counter count"),Before.Id.Entity);
            CounterProgress|=Now.Count<Before.Count;
        }
        if (Before.Kind==EKind::Door || Before.Kind==EKind::Platform || Before.Kind==EKind::Button)
        {
            if (!OnTrack(Before,Now)) return Refuse(TEXT("mover track or translated bounds"),Before.Id.Entity);
            if (Before.Kind==EKind::Door && (Now.Owner!=Before.Owner || Now.Enemy!=Before.Enemy)) return Refuse(TEXT("door linkage"),Before.Id.Entity);
        }
        else if (!Now.Origin.Equals(Before.Origin,.01) || !Now.Bounds.Min.Equals(Before.Bounds.Min,.01) || !Now.Bounds.Max.Equals(Before.Bounds.Max,.01)) return Refuse(TEXT("stationary origin or bounds"),Before.Id.Entity);
        if (Before.Kind!=EKind::Door && Before.Kind!=EKind::Platform && Before.Kind!=EKind::Light) continue;
        const bool Settled=Before.Kind==EKind::Light ? LightActivated : Before.Kind==EKind::Door ? Now.State==0.f && Now.Origin.Equals(Before.Pos2,.25) && Now.Velocity.IsNearlyZero(.25) :
            Callback(Server,Now.Use,TEXT("SUB_Null")) && (Callback(Server,Before.Use,TEXT("SUB_Null")) || Now.Origin.Z<Before.Origin.Z-1.0 || Now.Velocity.Z< -1.f);
        if (Before.bExpectedActivation) AllActiveSettled&=Settled;
        const bool Desired=Plan.DesiredDevice==0 || Before.Id.Entity==Plan.DesiredDevice || (DesiredOwner>0 && Before.Kind==EKind::Door && Before.Owner==DesiredOwner);
        if (!Desired) continue;
        ++Terminals; ExpectedTerminal|=Before.bExpectedActivation;
        Complete&=Settled;
    }
    const bool Delivered=!bSourceCommitted || Plan.bObservedSourceDelivery;
    if (Terminals>0 && Complete && AllActiveSettled && Delivered && !Out.bPendingDelay) Out.Status=EStatus::Complete;
    else if (CounterProgress && !ExpectedTerminal && AllActiveSettled && Delivered && !Out.bPendingDelay) Out.Status=EStatus::Progress;
    else Out.Status=EStatus::Pending;
    return true;
}
