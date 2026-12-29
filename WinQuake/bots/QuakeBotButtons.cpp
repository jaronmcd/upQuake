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
#include "QuakeBotButtons.h"
#include "QuakeBotArms.h"
#include "QuakeCUserMove.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotNavigator.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeBotWalkProbe.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    bool Word(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,uint32& Out,FString& Error)
    {
        FQuakeCDefinition Field;
        if (!Server.GetProgram().FindField(Name,Field)) { Error=FString::Printf(TEXT("Missing bot button field %s"),Name); return false; }
        return Server.GetHost().ReadEntityField(Entity,Field.Offset,1,&Out,Error);
    }
    bool Text(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FString& Out,FString& Error)
    {
        uint32 Value=0; if (!Word(Server,Entity,Name,Value,Error) || Value>MAX_int32) return false;
        Out=Server.GetRuntime().GetString(static_cast<int32>(Value)); return true;
    }
    bool Number(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float& Out,FString& Error)
    {
        uint32 Value=0; if (!Word(Server,Entity,Name,Value,Error)) return false;
        FMemory::Memcpy(&Out,&Value,sizeof(Out)); return FMath::IsFinite(Out);
    }
    bool Vector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]; float Values[3];
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values)); Out=FVector(Values[0],Values[1],Values[2]);
        return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
    }
    bool DoorOwner(FQuakeCServer& Server,int32 Door,int32& Out,bool& bValid,FString& Error)
    {
        Out=0; bValid=false; auto& Host=Server.GetHost(); uint32 Owner=0,MasterOwner=0;
        if (!Host.IsAlive(Door) || !Word(Server,Door,TEXT("owner"),Owner,Error)) return Error.IsEmpty();
        if (Owner>MAX_int32 || Owner<=static_cast<uint32>(Server.GetMaxClients()) || !Host.IsAlive(static_cast<int32>(Owner))) return true;
        if (!Word(Server,static_cast<int32>(Owner),TEXT("owner"),MasterOwner,Error)) return false;
        if (Owner!=MasterOwner) return true;
        // Stock LinkDoors creates a bounded ring of leaves sharing one
        // self-owned master. Do not follow an arbitrary or broken owner chain.
        int32 Current=static_cast<int32>(Owner); bool bContainsDoor=false;
        for (int32 Count=0; Count<32; ++Count)
        {
            if (!Host.IsAlive(Current)) return true;
            FString Class; uint32 Use=0,LeafOwner=0,Next=0; float Solid=0;
            if (!Text(Server,Current,TEXT("classname"),Class,Error) || !Word(Server,Current,TEXT("use"),Use,Error) ||
                !Word(Server,Current,TEXT("owner"),LeafOwner,Error) || !Word(Server,Current,TEXT("enemy"),Next,Error) ||
                !Number(Server,Current,TEXT("solid"),Solid,Error)) return false;
            if (!QuakeBotDevices::IsDoor(Class) || Solid!=4.f || LeafOwner!=Owner ||
                Use==0 || Use>MAX_int32 || Server.GetProgram().GetFunctionName(static_cast<int32>(Use))!=TEXT("door_use")) return true;
            bContainsDoor|=Current==Door;
            if (Next==Owner) { Out=static_cast<int32>(Owner); bValid=bContainsDoor; return true; }
            if (Next>MAX_int32 || Next<=static_cast<uint32>(Server.GetMaxClients())) return true;
            Current=static_cast<int32>(Next);
        }
        return true;
    }
    bool DoorButtonValid(FQuakeCServer& Server,int32 Door,int32 Button,const FString& Name,bool& bValid,FString& Error)
    {
        bValid=false; auto& Host=Server.GetHost();
        if (!Host.IsAlive(Door) || !Host.IsAlive(Button) || Name.IsEmpty()) return true;
        FString DoorClass,DoorName,ButtonClass,Target,Kill;
        uint32 DoorUse=0,ButtonTouch=0,ButtonUse=0; float DoorSolid=0,ButtonSolid=0;
        if (!Text(Server,Door,TEXT("classname"),DoorClass,Error) || !Text(Server,Door,TEXT("targetname"),DoorName,Error) ||
            !Word(Server,Door,TEXT("use"),DoorUse,Error) || !Number(Server,Door,TEXT("solid"),DoorSolid,Error) ||
            !Text(Server,Button,TEXT("classname"),ButtonClass,Error) || !Text(Server,Button,TEXT("target"),Target,Error) ||
            !Text(Server,Button,TEXT("killtarget"),Kill,Error) || !Word(Server,Button,TEXT("touch"),ButtonTouch,Error) ||
            !Word(Server,Button,TEXT("use"),ButtonUse,Error) || !Number(Server,Button,TEXT("solid"),ButtonSolid,Error)) return false;
        int32 Owner=0; bool bLinked=false;
        if (!DoorOwner(Server,Door,Owner,bLinked,Error)) return false;
        if (!bLinked) return true;
        const auto& Program=Server.GetProgram();
        bValid=QuakeBotDevices::IsDoor(DoorClass) && DoorName==Name && DoorSolid==4.f &&
            DoorUse>0 && DoorUse<=MAX_int32 && Program.GetFunctionName(static_cast<int32>(DoorUse))==TEXT("door_use") &&
            ButtonClass==TEXT("func_button") && Target==Name && Kill.IsEmpty() && ButtonSolid==4.f &&
            ButtonTouch>0 && ButtonTouch<=MAX_int32 && Program.GetFunctionName(static_cast<int32>(ButtonTouch))==TEXT("button_touch") &&
            ButtonUse>0 && ButtonUse<=MAX_int32 && Program.GetFunctionName(static_cast<int32>(ButtonUse))==TEXT("button_use");
        return true;
    }
    bool SafeSwim(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,const FVector& From,const FVector& To,
        int32 AllowedButton,bool& bSafe,FString& Error)
    {
        bSafe=false; TArray<FBox> Triggers;
        if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error)) return false;
        FBox Bounds(ForceInit); Bounds+=From+FVector(-16,-16,-24); Bounds+=From+FVector(16,16,32);
        Bounds+=To+FVector(-16,-16,-24); Bounds+=To+FVector(16,16,32);
        for (const FBox& Trigger : Triggers) if (Bounds.Intersect(Trigger)) return true;
        FQuakeCTraceResult Hit;
        if (!Trace.TraceEntityHull(From,To,FVector(-16,-16,-24),FVector(16,16,32),0,Client,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || (Hit.Fraction<1.f && (AllowedButton<=0 || Hit.HitEntity!=AllowedButton))) return true;
        const int32 Samples=FMath::Max(1,FMath::CeilToInt(FVector::Distance(From,To)/16.0));
        for (int32 I=0; I<=Samples; ++I)
        {
            const FVector Point=FMath::Lerp(From,To,static_cast<double>(I)/Samples);
            for (float Z : {-23.f,4.f,22.f})
            {
                int32 Contents=0;
                if (!Trace.PointContents(Point+FVector(0,0,Z),Contents,Error)) return false;
                if (Contents!=-3 && !(Z==22.f && Contents==-1)) return true;
            }
        }
        bSafe=true; return true;
    }
}

bool FQuakeBotButtons::ResolveDoorOwner(FQuakeCServer& Server,int32 Door,int32& Out,bool& bValid,FString& Error)
{
    return DoorOwner(Server,Door,Out,bValid,Error);
}

bool FQuakeBotButtons::CaptureSafeWalkingTriggers(FQuakeCServer& Server,TSet<int32>& Out,FString& Error,
    TMap<int32,TArray<FBox>>* OutConditional)
{
    Error.Reset(); Out.Reset(); if (OutConditional) OutConditional->Reset();
    auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    FQuakeCDefinition Solid,Touch;
    if (!Program.FindField(TEXT("solid"),Solid) || !Program.FindField(TEXT("touch"),Touch)) return true;
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 SolidWord=0,TouchWord=0; float Solidity=0;
        if (!Host.ReadEntityField(Entity,Solid.Offset,1,&SolidWord,Error) ||
            !Host.ReadEntityField(Entity,Touch.Offset,1,&TouchWord,Error)) return false;
        FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity));
        // Only a live touch trigger can refuse a walk, so only those are worth
        // the full predicate.
        if (!FMath::IsFinite(Solidity) || Solidity!=1.f || TouchWord==0) continue;
        bool bSafe=false; TArray<FBox> Closing;
        if (!IsSafeWalkingTrigger(Server,Entity,bSafe,Error,OutConditional ? &Closing : nullptr)) return false;
        if (!bSafe) continue;
        // A trigger with nothing to close is safe to cross anywhere. One that
        // closes a passage is safe only where that passage is not the walk.
        if (Closing.IsEmpty()) Out.Add(Entity);
        else if (OutConditional) OutConditional->Add(Entity,MoveTemp(Closing));
    }
    return true;
}

bool FQuakeBotButtons::CaptureWalkingTriggers(FQuakeCServer& Server,TArray<FBox>& OutUnsafe,TArray<int32>& OutUnsafeEntities,
    TMap<int32,TArray<FBox>>& OutConditional,FString& Error)
{
    // The same predicate on the same live touch triggers as the capture
    // above, asked as the bounds' scan meets each one.
    OutConditional.Reset();
    const FQuakeBotWalkProbe::FTriggerClassifier Classify=[&](int32 Entity,bool& bExcused,FString& Failure) {
        bool bSafe=false; TArray<FBox> Closing;
        if (!IsSafeWalkingTrigger(Server,Entity,bSafe,Failure,&Closing)) return false;
        bExcused=bSafe && Closing.IsEmpty();
        if (bSafe && !bExcused) OutConditional.Add(Entity,MoveTemp(Closing));
        return true;
    };
    return FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,OutUnsafe,Error,&OutUnsafeEntities,false,nullptr,&Classify);
}

bool FQuakeBotButtons::IsSafeWalkingTrigger(FQuakeCServer& Server,int32 Trigger,bool& bSafe,FString& Error,
    TArray<FBox>* OutClosingSweeps)
{
    Error.Reset(); bSafe=false; auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    if (Trigger<=Server.GetMaxClients() || !Host.IsAlive(Trigger)) return true;
    // Unrecognized programs retain conservative trigger handling. Validate
    // the complete vocabulary before using the stock callback contract.
    for (const TCHAR* Name : {TEXT("classname"),TEXT("solid"),TEXT("touch"),TEXT("use"),TEXT("owner"),TEXT("enemy"),
        TEXT("spawnflags"),TEXT("target"),TEXT("targetname"),TEXT("killtarget"),TEXT("delay"),TEXT("trigger_field"),TEXT("flags")})
    {
        FQuakeCDefinition Field; if (!Program.FindField(Name,Field)) return true;
    }
    uint32 Touch=0; float Solid=0;
    if (!Word(Server,Trigger,TEXT("touch"),Touch,Error) || !Number(Server,Trigger,TEXT("solid"),Solid,Error)) return false;
    if (Solid!=1.f || Touch==0) return true;
    const int32 MonsterJump=Program.FindFunction(TEXT("trigger_monsterjump_touch"));
    if (MonsterJump>0 && Touch==static_cast<uint32>(MonsterJump))
    {
        FString Class; if (!Text(Server,Trigger,TEXT("classname"),Class,Error)) return false;
        if (Class!=TEXT("trigger_monsterjump")) return true;
        // Stock monsterjump returns before changing a non-monster's movement.
        // This helper is shared across clients, so require that guard for all
        // live native clients instead of assuming their flags from the class.
        for (int32 Client=1; Client<=Server.GetMaxClients(); ++Client)
        {
            if (!Host.IsAlive(Client)) continue;
            float Flags=0; if (!Number(Server,Client,TEXT("flags"),Flags,Error)) return false;
            if (Flags<0.f || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) || (static_cast<int32>(Flags)&32)!=0) return true;
        }
        bSafe=true; return true;
    }
    TMap<int32,TArray<FBox>> Checked;
    auto OrdinaryGroup=[&](int32 Door,bool& bValid)->bool {
        bValid=false; int32 Master=0; bool bLinked=false;
        if (!DoorOwner(Server,Door,Master,bLinked,Error)) return false;
        // A door still awaiting its LinkDoors spawn think has no ring yet, so
        // the screen that runs as the map spawns sees every group as broken.
        // Predicting the grouping here admits the trigger, but the door itself
        // is still shut when the client arrives: an E4M4 walk admitted that way
        // was blocked by the door 23 units in. That needs the closed-door walk
        // rule, which decides whether the walk opens the door before reaching
        // it, not a group prediction here.
        if (!bLinked) return true;
        if (const TArray<FBox>* Known=Checked.Find(Master))
        {
            if (OutClosingSweeps) OutClosingSweeps->Append(*Known);
            bValid=true; return true;
        }
        TArray<FBox> Sweeps;
        int32 Current=Master;
        for (int32 Count=0; Count<32; ++Count)
        {
            float Flags=0; FString Target,Kill; uint32 Next=0;
            if (!Number(Server,Current,TEXT("spawnflags"),Flags,Error) || !Text(Server,Current,TEXT("target"),Target,Error) ||
                !Text(Server,Current,TEXT("killtarget"),Kill,Error) || !Word(Server,Current,TEXT("enemy"),Next,Error)) return false;
            // Touching a toggle track may leave it either way, and a target or
            // killtarget can run arbitrary additional game actions, so these
            // require an explicit device action rather than an ordinary walk.
            if (Flags<0.f || Flags>=float(MAX_int32) || (static_cast<int32>(Flags)&32)!=0 || !Target.IsEmpty() || !Kill.IsEmpty()) return true;
            if ((static_cast<int32>(Flags)&1)!=0)
            {
                // A reversed track closes when it is fired. id's own
                // door_blocked reverses a blocked door only while wait >= 0;
                // with a negative wait it squashes whatever stands in it and
                // the passage never returns, which is a deliberate action's
                // business, not a walk's. One that reopens by itself costs a
                // walk that stays clear of it nothing at all, so report where
                // it sweeps and let the caller keep its path out of there.
                if (!OutClosingSweeps) return true;
                float Wait=0; FVector Low,High,At,Shut;
                if (!Number(Server,Current,TEXT("wait"),Wait,Error) || !Vector(Server,Current,TEXT("absmin"),Low,Error) ||
                    !Vector(Server,Current,TEXT("absmax"),High,Error) || !Vector(Server,Current,TEXT("origin"),At,Error) ||
                    !Vector(Server,Current,TEXT("pos2"),Shut,Error)) return false;
                if (Wait<0.f) return true;
                // Stock door spawn swaps the poses of a reversed track, so
                // pos2 is where firing it sends the brush. Cover both ends:
                // the walk must miss the whole travel, not just the finish.
                FBox Sweep(Low,High); Sweep+=Low+Shut-At; Sweep+=High+Shut-At;
                if (!Sweep.IsValid) return true;
                Sweeps.Add(Sweep);
            }
            if (Next==static_cast<uint32>(Master))
            {
                if (OutClosingSweeps) OutClosingSweeps->Append(Sweeps);
                Checked.Add(Master,MoveTemp(Sweeps)); bValid=true; return true;
            }
            if (Next>MAX_int32 || Next<=static_cast<uint32>(Server.GetMaxClients()) || !Host.IsAlive(static_cast<int32>(Next))) return true;
            Current=static_cast<int32>(Next);
        }
        return true;
    };
    const int32 Automatic=Program.FindFunction(TEXT("door_trigger_touch")),Multiple=Program.FindFunction(TEXT("multi_touch"));
    if (Automatic>0 && Touch==static_cast<uint32>(Automatic))
    {
        uint32 Owner=0,Field=0;
        if (!Word(Server,Trigger,TEXT("owner"),Owner,Error)) return false;
        if (Owner>MAX_int32 || Owner<=static_cast<uint32>(Server.GetMaxClients()) || !Host.IsAlive(static_cast<int32>(Owner))) return true;
        int32 Master=0; bool bLinked=false;
        if (!DoorOwner(Server,static_cast<int32>(Owner),Master,bLinked,Error)) return false;
        if (!bLinked || Master!=static_cast<int32>(Owner)) return true;
        if (!Word(Server,Master,TEXT("trigger_field"),Field,Error)) return false;
        if (Field!=static_cast<uint32>(Trigger)) return true;
        return OrdinaryGroup(Master,bSafe);
    }
    if (Multiple<=0 || Touch!=static_cast<uint32>(Multiple)) return true;
    FString Class,Target,Kill; float Delay=0;
    if (!Text(Server,Trigger,TEXT("classname"),Class,Error) || !Text(Server,Trigger,TEXT("target"),Target,Error) ||
        !Text(Server,Trigger,TEXT("killtarget"),Kill,Error) || !Number(Server,Trigger,TEXT("delay"),Delay,Error)) return false;
    // Stock trigger_secret is a trigger_once that also counts a secret: the
    // same multi_touch, the same wait of -1, and SUB_UseTargets on its own
    // target. Its contract for a walk is therefore identical, and leaving it
    // out by classname alone refused twenty of these across the episode maps,
    // most of them firing nothing whatever.
    if ((Class!=TEXT("trigger_once") && Class!=TEXT("trigger_multiple") && Class!=TEXT("trigger_secret")) ||
        !Kill.IsEmpty() || Delay!=0.f) return true;
    // Stock message-only touches have no action beyond their own reset or
    // removal. A target whose recipients are all gone has the same contract;
    // check live recipients again on every use so a later spawn is not trusted.
    if (Target.IsEmpty()) { bSafe=true; return true; }
    int32 Matched=0;
    // QuakeC find(world, targetname, target) includes client edicts too.
    for (int32 Entity=1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FString Name; if (!Text(Server,Entity,TEXT("targetname"),Name,Error)) return false;
        if (Name!=Target) continue;
        if (++Matched>128) return true;
        bool bValid=false; if (!OrdinaryGroup(Entity,bValid)) return false;
        if (!bValid) return true;
    }
    bSafe=true; return true;
}

bool FQuakeBotButtons::CheckGroundContact(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,int32 InButton,
    const FVector& Origin,const FVector& Target,bool& bSafe,FString& Error)
{
    bSafe=false;
    const FVector Mins(-16,-16,-24),Maxs(16,16,32),End(Target.X,Target.Y,Origin.Z);
    FQuakeCTraceResult Hit;
    if (Client<=0 || Origin.ContainsNaN() || Target.ContainsNaN()) return true;
    // A thin downward button may become the client's floor during the press.
    // Permit that contact only over independently verified static support.
    bool FloorButton=false;
    if (InButton>Server.GetMaxClients() && Server.GetHost().IsAlive(InButton))
    {
        FString Class; uint32 Touch=0,Use=0; float MoveType=0; FVector Min,Max,Pos1,Pos2;
        if (!Text(Server,InButton,TEXT("classname"),Class,Error) || !Word(Server,InButton,TEXT("touch"),Touch,Error) ||
            !Word(Server,InButton,TEXT("use"),Use,Error) || !Number(Server,InButton,TEXT("movetype"),MoveType,Error) ||
            !Vector(Server,InButton,TEXT("absmin"),Min,Error) || !Vector(Server,InButton,TEXT("absmax"),Max,Error) ||
            !Vector(Server,InButton,TEXT("pos1"),Pos1,Error) || !Vector(Server,InButton,TEXT("pos2"),Pos2,Error)) return false;
        const FVector Stroke=Pos2-Pos1;
        // Physical height at most16, plus one unit of relink padding per side.
        FloorButton=Class==TEXT("func_button") && MoveType==7 && Max.Z-Min.Z<=18 && Max.Z-Min.Z>2 &&
            Stroke.Z<0 && Stroke.Z>=-16 && Stroke.SizeSquared2D()<.01 && Touch>0 && Touch<=MAX_int32 && Use>0 && Use<=MAX_int32 &&
            Server.GetProgram().GetFunctionName(static_cast<int32>(Touch))==TEXT("button_touch") &&
            Server.GetProgram().GetFunctionName(static_cast<int32>(Use))==TEXT("button_use");
    }
    if (!Trace.TraceEntityHull(Origin,End,Mins,Maxs,0,Client,Hit,Error)) return false;
    if (Hit.bStartSolid || Hit.bAllSolid || (Hit.Fraction<1.f && (InButton<=0 || Hit.HitEntity!=InButton))) return true;
    // Stop the proof at the actual brush contact. Sweeping or sampling the
    // brush center would reject the very button the client intends to touch.
    const FVector Contact=Hit.EndPosition;
    const double Distance=FVector::Dist2D(Origin,Contact);
    if (Distance>128.0) return true;
    const int32 Samples=FMath::Max(1,FMath::CeilToInt(Distance/16.0));
    for (int32 I=0; I<=Samples; ++I)
    {
        const FVector Point=FMath::Lerp(Origin,Contact,static_cast<double>(I)/Samples);
        FQuakeCTraceResult Floor; int32 Contents=0;
        if (!Trace.TraceEntityHull(Point+FVector(0,0,2),Point-FVector(0,0,18),Mins,Maxs,0,Client,Floor,Error) ||
            !Trace.PointContents(Point-FVector(0,0,23),Contents,Error)) return false;
        if (Contents!=-1) return true;
        if (FloorButton && (Floor.HitEntity==InButton || Floor.bStartSolid))
        {
            FQuakeCTraceResult Support; bool Blocked=false;
            if (!Trace.TraceWorldHull(Point+FVector(0,0,2),Point-FVector(0,0,18),Mins,Maxs,Support,Error) ||
                !Trace.HasSolidEntityInBox(FBox(Point+Mins,Point+Maxs),Client,Blocked,Error,InButton)) return false;
            if (Blocked || Support.bStartSolid || Support.bAllSolid || Support.Fraction>=1 || Support.PlaneNormal.Z<.7) return true;
        }
        else if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1.f || Floor.PlaneNormal.Z<.7 ||
            Floor.HitEntity==InButton) return true;
    }
    FBox Bounds(ForceInit); Bounds+=Origin+Mins; Bounds+=Origin+Maxs; Bounds+=Contact+Mins; Bounds+=Contact+Maxs;
    TArray<FBox> Triggers;
    if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error)) return false;
    for (const FBox& Trigger : Triggers) if (Bounds.Intersect(Trigger)) return true;
    bSafe=true; return true;
}

bool FQuakeBotButtons::PlanNearbySubmerged(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,
    const FVector& Origin,float Time,bool& bFound,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotButtonPlan);
    Reset(); bSucceeded=false; bFound=false; Error.Reset(); auto& Host=Server.GetHost();
    if (Client<=0 || Client>Server.GetMaxClients() || !FMath::IsFinite(Time) || Origin.ContainsNaN())
    { Error=TEXT("Invalid submerged button request"); return false; }
    int32 Contents=0;
    if (!Trace.PointContents(Origin,Contents,Error)) return false;
    if (Contents!=-3) return true;
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FString Class,Target; FVector Min,Max; uint32 Touch=0;
        if (!Text(Server,Entity,TEXT("classname"),Class,Error)) return false;
        if (Class!=TEXT("func_button")) continue;
        if (!Text(Server,Entity,TEXT("target"),Target,Error) || !Word(Server,Entity,TEXT("touch"),Touch,Error) ||
            !Vector(Server,Entity,TEXT("absmin"),Min,Error) || !Vector(Server,Entity,TEXT("absmax"),Max,Error)) return false;
        if (Target.IsEmpty() || Touch>MAX_int32 || Server.GetProgram().GetFunctionName(static_cast<int32>(Touch))!=TEXT("button_touch") ||
            Min.X>Max.X || Min.Y>Max.Y || Min.Z>Max.Z || Max.Z-Min.Z>16) continue;
        const FVector Goal((Min.X+Max.X)*.5,(Min.Y+Max.Y)*.5,Max.Z+25);
        if (FVector::DistSquared2D(Origin,Goal)>96.0*96.0 || FMath::Abs(Origin.Z-Goal.Z)>64) continue;
        bool bSafe=false;
        if (!SafeSwim(Server,Trace,Client,Origin,Goal,0,bSafe,Error)) return false;
        if (!bSafe) continue;
        for (int32 D=Server.GetMaxClients()+1; D<Host.GetEntityCount(); ++D)
        {
            if (!Host.IsAlive(D)) continue;
            FString DoorClass,DoorName; FVector DoorMin,DoorMax;
            if (!Text(Server,D,TEXT("classname"),DoorClass,Error)) return false;
            if (!QuakeBotDevices::IsDoor(DoorClass)) continue;
            if (!Text(Server,D,TEXT("targetname"),DoorName,Error) || !Vector(Server,D,TEXT("absmin"),DoorMin,Error) ||
                !Vector(Server,D,TEXT("absmax"),DoorMax,Error)) return false;
            if (DoorName!=Target || FVector::DistSquared2D(Goal,(DoorMin+DoorMax)*.5)>256.0*256.0) continue;
            if (!Number(Server,D,TEXT("state"),DoorState,Error)) return false;
            // In stock Quake, state 1 is a closed, stationary door.
            if (DoorState!=1.f) continue;
            Door=D; Button=Entity; DoorGeneration=Host.GetEntityGeneration(Door); ButtonGeneration=Host.GetEntityGeneration(Button);
            StartTime=Time; TargetName=DoorName; bApproached=true; SwimTrace=&Trace; SwimClient=Client; bFound=true; return true;
        }
    }
    // A shootable secret floor can be the only exit from a pool. Discover it only by a clear
    // downward sight trace from the bot's own eyes; never search hidden doors through walls.
    FVector View;
    if (!Vector(Server,Client,TEXT("view_ofs"),View,Error)) return false;
    FQuakeCTraceResult Below;
    if (!Trace.TraceLine(Origin+View,Origin-FVector(0,0,96),0,Client,Below,Error)) return false;
    if (!Below.bStartSolid && !Below.bAllSolid && Below.Fraction<1.f && Below.PlaneNormal.Z>=.7 &&
        Below.HitEntity>Server.GetMaxClients() && Host.IsAlive(Below.HitEntity))
    {
        FString Class; uint32 Pain=0; float Damage=0.f;
        if (!Text(Server,Below.HitEntity,TEXT("classname"),Class,Error) ||
            !Word(Server,Below.HitEntity,TEXT("th_pain"),Pain,Error) ||
            !Number(Server,Below.HitEntity,TEXT("takedamage"),Damage,Error)) return false;
        if (QuakeBotDevices::IsDoor(Class) && Damage>0.f && Pain<=MAX_int32 &&
            Server.GetProgram().GetFunctionName(static_cast<int32>(Pain))==TEXT("fd_secret_use"))
        {
            if (!Vector(Server,Below.HitEntity,TEXT("origin"),SecretStart,Error)) return false;
            Door=Button=Below.HitEntity; DoorGeneration=ButtonGeneration=Host.GetEntityGeneration(Door);
            StartTime=Time; SwimTrace=&Trace; SwimClient=Client; bSwimSecret=true; bFound=true;
        }
    }
    return true;
}

bool FQuakeBotButtons::Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
    int32 InDoor,int32 Client,const FVector& Origin,float Time,bool& bFound,FString& Error)
{
    return StartSequence(Server,Trace,Navigator,InDoor,Client,Origin,FVector::ZeroVector,Time,false,bFound,Error);
}

bool FQuakeBotButtons::PlanPlatform(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
    int32 Platform,int32 Client,const FVector& Origin,const FVector& BoardingFloor,float Time,bool& bFound,FString& Error)
{
    return StartSequence(Server,Trace,Navigator,Platform,Client,Origin,BoardingFloor,Time,true,bFound,Error);
}

bool FQuakeBotButtons::Advance(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,int32 WaterLevel,
    float Time,FQuakeCPlayerCommand& Command,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotButtonAdvance);
    Error.Reset(); auto& Host=Server.GetHost();
    if (!IsActive()) return true;
    if (Prerequisite) return AdvancePrerequisite(Server,Navigator,Origin,WaterLevel,Time,Command,Error);
    if (bSequence) return AdvanceSequence(Server,Navigator,Origin,WaterLevel,Time,Command,Error);
    if (!Host.IsAlive(Door) || !Host.IsAlive(Button) || Host.GetEntityGeneration(Door)!=DoorGeneration ||
        Host.GetEntityGeneration(Button)!=ButtonGeneration || Time<StartTime || Time-StartTime>15.f)
    { Reset(); return true; }
    if (bSwimSecret)
    {
        // Keep this attempt bounded and safe as the world moves. Do not fire at another player,
        // an unshootable replacement or a door that is no longer the one first seen.
        if (WaterLevel<2 || !SwimTrace || SwimClient<=0) { Reset(); return true; }
        FVector DoorOrigin,View; FString Class; uint32 Pain=0; float Damage=0.f;
        if (!Vector(Server,Door,TEXT("origin"),DoorOrigin,Error) || !Vector(Server,SwimClient,TEXT("view_ofs"),View,Error) ||
            !Text(Server,Door,TEXT("classname"),Class,Error) || !Word(Server,Door,TEXT("th_pain"),Pain,Error) ||
            !Number(Server,Door,TEXT("takedamage"),Damage,Error)) return false;
        // A slowly moving secret door can travel less than one unit in a frame; its stock
        // callback is disabled as soon as it starts, so recognize that first small movement.
        if (!DoorOrigin.Equals(SecretStart,.01)) { bSucceeded=true; Reset(); return true; }
        FQuakeCTraceResult Below;
        if (!SwimTrace->TraceLine(Origin+View,Origin-FVector(0,0,96),0,SwimClient,Below,Error)) return false;
        if (!QuakeBotDevices::IsDoor(Class) || Damage<=0.f || Pain>MAX_int32 ||
            Server.GetProgram().GetFunctionName(static_cast<int32>(Pain))!=TEXT("fd_secret_use") ||
            Below.bStartSolid || Below.bAllSolid || Below.Fraction>=1.f || Below.HitEntity!=Door || Below.PlaneNormal.Z<.7)
        { Reset(); return true; }
        float Weapon=0.f,Shells=0.f,Items=0.f;
        if (!Number(Server,SwimClient,TEXT("weapon"),Weapon,Error) || !Number(Server,SwimClient,TEXT("ammo_shells"),Shells,Error) ||
            !Number(Server,SwimClient,TEXT("items"),Items,Error)) return false;
        if (Items<0.f || Items>=16777216.f) { Error=TEXT("Invalid submerged secret weapon state"); return false; }
        Command.ViewAngles=FVector(89.0,Command.ViewAngles.Y,0.0);
        Command.ForwardMove=Command.SideMove=Command.UpMove=0.f;
        // A shotgun opens a door without firing explosives or discharging lightning underwater.
        // If there are no shells, an axe can reach only a nearby face.
        const int32 Game=FQuakeCUserMove::GetGame();
        const bool bShells=(Shells>0.f || Game==2) && (static_cast<uint32>(Items)&1u)!=0;
        if (bShells)
        {
            if (Weapon!=1.f) Command.Impulse=FQuakeBotArms::PlainImpulse(Game,true);
            else Command.bAttack=true;
        }
        else if (FVector::Distance(Origin+View,Below.EndPosition)<=60.0)
        {
            if (Weapon!=4096.f) Command.Impulse=FQuakeBotArms::PlainImpulse(Game,false);
            else Command.bAttack=true;
        }
        else Reset();
        return true;
    }
    FString DoorClass,DoorTarget,ButtonClass,ButtonTarget;
    if (!Text(Server,Door,TEXT("classname"),DoorClass,Error) || !Text(Server,Door,TEXT("targetname"),DoorTarget,Error) ||
        !Text(Server,Button,TEXT("classname"),ButtonClass,Error) || !Text(Server,Button,TEXT("target"),ButtonTarget,Error)) return false;
    if (DoorTarget!=TargetName || ButtonClass!=TEXT("func_button") || ButtonTarget!=TargetName ||
        (bPlatformAction ? !QuakeBotDevices::IsPlat(DoorClass) : !QuakeBotDevices::IsDoor(DoorClass)))
    { Reset(); return true; }
    if (bPlatformAction)
    {
        FVector Current,Velocity;
        if (!Vector(Server,Door,TEXT("origin"),Current,Error) || !Vector(Server,Door,TEXT("velocity"),Velocity,Error)) return false;
        // Stock plat_use consumes the use callback as it starts descending.
        // Accept the observed downward motion only after the button approach;
        // otherwise an unrelated or replaced callback cancels the attempt.
        if (bApproached && Current.Z<=PlatformStart.Z && (Current.Z<PlatformStart.Z-1 || Velocity.Z< -1))
        { bSucceeded=true; Reset(); return true; }
        if (!bContactButtonMoving)
        {
            bool bValid=false;
            if (!FQuakeBotPlatforms::ValidateButton(Server,PlatformLink,bValid,Error)) return false;
            if (!bValid) { Reset(); return true; }
        }
    }
    else
    {
        if (!SwimTrace)
        {
            bool bValid=false;
            if (!DoorButtonValid(Server,Door,Button,TargetName,bValid,Error)) return false;
            if (!bValid) { Reset(); return true; }
        }
        float State=0; if (!Number(Server,Door,TEXT("state"),State,Error)) return false;
        if (State!=DoorState) { bSucceeded=true; Reset(); return true; }
    }
    if (ContactTrace)
    {
        FVector Min,Max;
        if (!Vector(Server,Button,TEXT("absmin"),Min,Error) || !Vector(Server,Button,TEXT("absmax"),Max,Error)) return false;
        if (!bContactButtonMoving && (!Min.Equals(ContactButtonBounds.Min,1.f) || !Max.Equals(ContactButtonBounds.Max,1.f)))
        {
            const FBox Player(Origin+FVector(-16,-16,-24),Origin+FVector(16,16,32));
            if (!bApproached || !Player.Intersect(ContactButtonBounds.ExpandBy(2))) { Reset(); return true; }
            // The stock button travels before it fires its targets. Wait at
            // the touched face instead of chasing the brush into a wall.
            bContactButtonMoving=true;
        }
        if (bContactButtonMoving) { Command.ForwardMove=Command.SideMove=Command.UpMove=0; return true; }
    }
    if (SwimTrace)
    {
        if (WaterLevel<2) { Reset(); return true; }
        FVector Min,Max; uint32 Touch=0;
        if (!Vector(Server,Button,TEXT("absmin"),Min,Error) || !Vector(Server,Button,TEXT("absmax"),Max,Error) ||
            !Word(Server,Button,TEXT("touch"),Touch,Error)) return false;
        if (Touch>MAX_int32 || Server.GetProgram().GetFunctionName(static_cast<int32>(Touch))!=TEXT("button_touch") ||
            Min.X>Max.X || Min.Y>Max.Y || Min.Z>Max.Z || Max.Z-Min.Z>16) { Reset(); return true; }
        const FVector Goal((Min.X+Max.X)*.5,(Min.Y+Max.Y)*.5,Max.Z+25);
        const bool bAbove=FVector::DistSquared2D(Origin,Goal)<12.0*12.0 && FMath::Abs(Origin.Z-Goal.Z)<12;
        const FVector Next=bAbove ? Origin-FVector(0,0,4) : Goal;
        bool bSafe=false;
        if (!SafeSwim(Server,*SwimTrace,SwimClient,Origin,Next,bAbove ? Button : 0,bSafe,Error)) return false;
        if (!bSafe) { Reset(); return true; }
        const FVector Delta=Goal-Origin;
        Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
        Command.ForwardMove=bAbove ? 0.f : 160.f;
        Command.UpMove=bAbove ? -200.f : static_cast<float>(FMath::Clamp(Delta.Z*6.0,-200.0,200.0));
        Command.SideMove=0.f; return true;
    }
    if (!bApproached)
    {
        bool bArrived=false;
        if (!Navigator.Advance(Origin,Command,bArrived,Error)) return false;
        if (Navigator.IsRouteBlocked()) { Reset(); return true; }
        if (!bArrived) { Navigator.SteerSwimming(Origin,WaterLevel,Command); return true; }
        bApproached=true;
    }
    FVector Min,Max;
    if (!Vector(Server,Button,TEXT("absmin"),Min,Error) || !Vector(Server,Button,TEXT("absmax"),Max,Error)) return false;
    const FVector Direction=(Min+Max)*.5-Origin;
    if (ContactTrace)
    {
        bool bSafe=false;
        if (!CheckGroundContact(Server,*ContactTrace,ContactClient,Button,Origin,(Min+Max)*.5,bSafe,Error)) return false;
        if (!bSafe) { Reset(); return true; }
    }
    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
    Command.ForwardMove=220.f; Command.SideMove=Command.UpMove=0.f;
    return true;
}
