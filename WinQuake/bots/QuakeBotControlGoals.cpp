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
#include "QuakeBotControlGoals.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotActionEffects.h"
#include "QuakeBotButtons.h"
#include "QuakeBotSenses.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"

namespace
{
    bool ControlWord(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,uint32& Out,FString& Error)
    {
        FQuakeCDefinition Field;
        if (!Server.GetProgram().FindField(Name,Field)) { Error=TEXT("Missing control state field"); return false; }
        return Server.GetHost().ReadEntityField(Entity,Field.Offset,1,&Out,Error);
    }
    bool ControlText(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FString& Out,FString& Error)
    {
        uint32 Word=0; if (!ControlWord(Server,Entity,Name,Word,Error)) return false;
        if (Word>MAX_int32) { Error=TEXT("Invalid control state string"); return false; }
        Out=Server.GetRuntime().GetString(int32(Word)); return true;
    }
    bool ControlVector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]; float Values[3];
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values)); Out=FVector(Values[0],Values[1],Values[2]); return !Out.ContainsNaN();
    }
}

void FQuakeBotControlGoals::Reset()
{
    Attempts.Reset(); MemoryServer=nullptr; MemoryClient=0; MemoryClientGeneration=0; LastTime=-1.f;
}

bool FQuakeBotControlGoals::PrepareMemory(FQuakeCServer& Server,int32 Client,float Time)
{
    if (Client<=0 || Client>Server.GetMaxClients() || !Server.GetHost().IsAlive(Client) || !FMath::IsFinite(Time))
    { Reset(); return false; }
    const uint64 Generation=Server.GetHost().GetEntityGeneration(Client);
    if (MemoryServer!=&Server || MemoryClient!=Client || MemoryClientGeneration!=Generation || (LastTime>=0.f && Time<LastTime)) Reset();
    MemoryServer=&Server; MemoryClient=Client; MemoryClientGeneration=Generation; LastTime=Time;
    // Keep failed-attempt counts after their retry interval, but never keep
    // an old session's outcome indefinitely. State changes release it sooner.
    Attempts.RemoveAll([&](const FAttempt& Old) { return Time-Old.Recorded>120.f ||
        !Server.GetHost().IsAlive(Old.Mechanism) || Server.GetHost().GetEntityGeneration(Old.Mechanism)!=Old.MechanismGeneration ||
        (Old.Outcome==EOutcome::PlanRefused && (!Server.GetHost().IsAlive(Old.Source) ||
            Server.GetHost().GetEntityGeneration(Old.Source)!=Old.Generation)); });
    return true;
}

bool FQuakeBotControlGoals::Snapshot(FQuakeCServer& Server,const FGoal& Goal,FGoal& Out,bool& bValid,FString& Error)
{
    bValid=false; Out=Goal; auto& Host=Server.GetHost();
    if (Goal.Device<=Server.GetMaxClients() || !Host.IsAlive(Goal.Device) ||
        (Goal.DeviceGeneration && Goal.DeviceGeneration!=Host.GetEntityGeneration(Goal.Device))) return true;
    if (Out.Source<=Server.GetMaxClients()) { Out.Source=Goal.Device; Out.Generation=Host.GetEntityGeneration(Goal.Device); }
    else if (!Out.Generation && Host.IsAlive(Out.Source)) Out.Generation=Host.GetEntityGeneration(Out.Source);
    FString Class; if (!ControlText(Server,Goal.Device,TEXT("classname"),Class,Error)) return false;
    const bool Door=QuakeBotDevices::IsDoor(Class);
    if (!Door && !QuakeBotDevices::IsPlat(Class) && Class!=TEXT("light")) return true;
    int32 Mechanism=Goal.Device;
    if (Door)
    {
        bool Linked=false;
        if (!FQuakeBotButtons::ResolveDoorOwner(Server,Goal.Device,Mechanism,Linked,Error)) return false;
        if (!Linked) return true;
    }
    const uint64 Generation=Host.GetEntityGeneration(Mechanism);
    if ((Goal.Mechanism && Goal.Mechanism!=Mechanism) ||
        (Goal.MechanismGeneration && Goal.MechanismGeneration!=Generation)) return true;
    Out.DeviceGeneration=Host.GetEntityGeneration(Goal.Device); Out.Mechanism=Mechanism; Out.MechanismGeneration=Generation;
    uint64 Hash=14695981039346656037ull;
    const auto Mix=[&](uint64 Value) { Hash^=Value; Hash*=1099511628211ull; };
    int32 Entity=Mechanism;
    for (int32 Leaf=0; Leaf<64; ++Leaf)
    {
        if (Entity<=Server.GetMaxClients() || !Host.IsAlive(Entity)) return true;
        Mix(uint64(Entity)); Mix(Host.GetEntityGeneration(Entity));
        for (const TCHAR* Name : {TEXT("classname"),TEXT("target"),TEXT("targetname"),TEXT("killtarget"),TEXT("model")})
        {
            FString Value; if (!ControlText(Server,Entity,Name,Value,Error)) return false;
            for (const TCHAR Ch : Value) Mix(uint64(Ch));
            Mix(0);
        }
        for (const TCHAR* Name : {TEXT("use"),TEXT("touch"),TEXT("blocked"),TEXT("owner")})
        { uint32 Word=0; if (!ControlWord(Server,Entity,Name,Word,Error)) return false; Mix(Word); }
        for (const TCHAR* Name : {TEXT("state"),TEXT("spawnflags"),TEXT("count"),TEXT("solid"),TEXT("movetype"),
            TEXT("style"),TEXT("wait"),TEXT("delay"),TEXT("speed")})
        {
            uint32 Word=0; float Value=0;
            if (!ControlWord(Server,Entity,Name,Word,Error)) return false;
            FMemory::Memcpy(&Value,&Word,sizeof(Value));
            if (!FMath::IsFinite(Value)) { Error=TEXT("Invalid control mechanism state"); return false; }
            Mix(Word);
        }
        // Scheduler timestamps change while a native device is simply waiting.
        // Remember stable state and coarse geometry instead of those clocks.
        for (const TCHAR* Name : {TEXT("origin"),TEXT("pos1"),TEXT("pos2"),TEXT("absmin"),TEXT("absmax")})
        {
            FVector Value; if (!ControlVector(Server,Entity,Name,Value,Error)) return false;
            if (Value.GetAbsMax()>1000000.0) { Error=TEXT("Invalid control mechanism geometry"); return false; }
            for (int32 Axis=0; Axis<3; ++Axis) Mix(uint64(FMath::RoundToInt64(Value[Axis]/4.0)));
        }
        if (!Door) { bValid=true; break; }
        uint32 Next=0; if (!ControlWord(Server,Entity,TEXT("enemy"),Next,Error)) return false;
        if (Next==uint32(Mechanism)) { bValid=true; break; }
        if (Next>MAX_int32) return true;
        Entity=int32(Next);
    }
    if (bValid) Out.StateSignature=Hash;
    return true;
}

const TCHAR* FQuakeBotControlGoals::Describe(EPurpose Purpose)
{
    switch (Purpose)
    {
    case EPurpose::Lift: return TEXT("calling lift");
    case EPurpose::HazardCover: return TEXT("covering hazard");
    case EPurpose::Lighting: return TEXT("turning on lights");
    default: return TEXT("opening passage");
    }
}

bool FQuakeBotControlGoals::RecordOutcome(FQuakeCServer& Server,const FGoal& Goal,EOutcome Outcome,float Time,FString& Error)
{
    Error.Reset();
    if (!PrepareMemory(Server,Goal.Observer,Time)) return true;
    FGoal Current; bool Valid=false;
    if (!Snapshot(Server,Goal,Current,Valid,Error)) return false;
    if (!Valid) return true;
    const auto Same=[&](const FAttempt& Old) { return Old.Mechanism==Current.Mechanism &&
        Old.MechanismGeneration==Current.MechanismGeneration; };
    Attempts.RemoveAll([&](const FAttempt& Old) { return Same(Old) && Old.StateSignature!=Current.StateSignature; });
    uint8 Failures=0;
    for (const FAttempt& Old : Attempts)
        if (Same(Old) && (Outcome!=EOutcome::PlanRefused || (Old.Source==Current.Source && Old.Generation==Current.Generation)))
            Failures=FMath::Max(Failures,Old.Failures);
    if (Outcome==EOutcome::PlanRefused || Outcome==EOutcome::Failed) Failures=FMath::Min<uint8>(Failures+1,5);
    if (Outcome==EOutcome::Completed) Failures=0;
    Attempts.RemoveAll([&](const FAttempt& Old) { return Same(Old) &&
        (Outcome!=EOutcome::PlanRefused || (Old.Source==Current.Source && Old.Generation==Current.Generation)); });
    float Delay=1.f;
    switch (Outcome)
    {
    case EOutcome::PlanRefused: Delay=FMath::Min(20.f,2.f*float(1u<<FMath::Max(0,int32(Failures)-1))); break;
    case EOutcome::Failed: Delay=FMath::Min(60.f,8.f*float(1u<<FMath::Max(0,int32(Failures)-1))); break;
    case EOutcome::Started: Delay=90.f; break;
    case EOutcome::Completed: Delay=120.f; break;
    case EOutcome::Interrupted: Delay=.75f; break;
    }
    if (Attempts.Num()>=64) Attempts.RemoveAt(0);
    Attempts.Add({Current.Source,Current.Mechanism,Current.Generation,Current.MechanismGeneration,Current.StateSignature,
        Time,Time+Delay,Failures,Outcome});
    return true;
}

bool FQuakeBotControlGoals::IsSuppressed(FQuakeCServer& Server,const FGoal& Goal,float Time,bool& Out,FString& Error)
{
    Out=true; Error.Reset();
    if (!PrepareMemory(Server,Goal.Observer,Time)) return true;
    FGoal Current; bool Valid=false;
    if (!Snapshot(Server,Goal,Current,Valid,Error)) return false;
    if (!Valid) return true;
    Attempts.RemoveAll([&](const FAttempt& Old) { return Old.Mechanism==Current.Mechanism &&
        Old.MechanismGeneration==Current.MechanismGeneration && Old.StateSignature!=Current.StateSignature; });
    Out=Attempts.ContainsByPredicate([&](const FAttempt& Old) { return Old.Mechanism==Current.Mechanism &&
        Old.MechanismGeneration==Current.MechanismGeneration && Old.StateSignature==Current.StateSignature && Time<Old.RetryAt &&
        (Old.Outcome!=EOutcome::PlanRefused || (Old.Source==Current.Source && Old.Generation==Current.Generation)); });
    return true;
}

bool FQuakeBotControlGoals::Find(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,const FVector& Origin,
    const FVector& ViewAngles,double FieldOfView,const FVector* TravelGoal,float Time,TArray<FGoal>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    if (&Trace.GetServer()!=&Server || Client<=0 || Client>Server.GetMaxClients() || Origin.ContainsNaN() ||
        ViewAngles.ContainsNaN() || !FMath::IsFinite(Time)) return true;
    if (!PrepareMemory(Server,Client,Time)) return true;
    FQuakeCDefinition Class,View;
    if (!Server.GetProgram().FindField(TEXT("classname"),Class) || !Server.GetProgram().FindField(TEXT("view_ofs"),View)) return true;
    FVector Offset; if (!ControlVector(Server,Client,TEXT("view_ofs"),Offset,Error)) return false;
    const FVector Eye=Origin+Offset;
    struct FSource { int32 Entity=0; bool Trigger=false; double Distance=0; };
    TArray<FSource> Sources; auto& Host=Server.GetHost();
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 Word=0;
        if (!Host.ReadEntityField(Entity,Class.Offset,1,&Word,Error) || Word>MAX_int32) return false;
        const FString Name=Server.GetRuntime().GetString(int32(Word));
        const bool Trigger=Name==TEXT("trigger_once");
        if (!Trigger && Name!=TEXT("func_button")) continue;
        FVector Min,Max;
        if (!ControlVector(Server,Entity,TEXT("absmin"),Min,Error) || !ControlVector(Server,Entity,TEXT("absmax"),Max,Error)) return false;
        const FBox Bounds(Min,Max); if (!Bounds.IsValid) continue;
        const FVector Target=Trigger ? Bounds.GetClosestPointTo(Eye) : Bounds.GetCenter();
        const double Distance=FVector::DistSquared(Eye,Target);
        // Invisible touch areas are local affordances, not switches spotted
        // across the level. Brush buttons require the ordinary view cone.
        if (Distance>FMath::Square(Trigger ? 192.0 : 1024.0) ||
            (!Trigger && !FQuakeBotSenses::InViewCone(ViewAngles,Target-Eye,FieldOfView))) continue;
        FQuakeCTraceResult Hit;
        if (!Trace.TraceLine(Eye,Target,0,Client,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || (Hit.Fraction<1.f && Hit.HitEntity!=Entity)) continue;
        Sources.Add({Entity,Trigger,Distance});
    }
    Sources.Sort([](const FSource& A,const FSource& B) { return A.Distance<B.Distance; });
    const int32 Light=FQuakeBotSenses::SampleLight(Trace,Origin);
    for (const FSource& Source : TConstArrayView<FSource>(Sources).Left(8))
    {
        FQuakeBotActionEffects::FPlan Effects; bool Supported=false;
        if (!FQuakeBotActionEffects::Capture(Server,Source.Entity,0,Client,Effects,Supported,Error)) return false;
        if (!Supported) continue;
        FGoal Best; Best.Source=Source.Entity; Best.Generation=Host.GetEntityGeneration(Source.Entity); Best.bTrigger=Source.Trigger; Best.Observer=Client;
        double MotionSeconds=0,SourceSeconds=0;
        for (const auto& Contract : Effects.Contracts)
            if (Contract.Speed>0)
            {
                const double Duration=FVector::Distance(Contract.Pos1,Contract.Pos2)/Contract.Speed;
                if (Contract.Id.Entity==Source.Entity) SourceSeconds=Duration;
                else MotionSeconds=FMath::Max(MotionSeconds,Duration);
            }
        Best.ActionSeconds=Effects.DelayBudget+MotionSeconds+SourceSeconds;
        bool ClosesPassage=false;
        for (const auto& Device : Effects.Contracts)
        {
            using EKind=FQuakeBotActionEffects::EKind;
            double Benefit=0; EPurpose Purpose=EPurpose::Passage;
            // BSP movers can have origin zero while their brush bounds are
            // elsewhere in the map. A passage belongs to its physical floor.
            const FVector Center=Device.Bounds.GetCenter();
            FVector Destination=Device.Kind==EKind::Light ? Device.Origin : FVector(Center.X,Center.Y,Device.Bounds.Min.Z+1.0);
            if (Device.Kind==EKind::Light && (int32(Device.Flags)&1)!=0 && Light<180 &&
                FVector::DistSquared(Origin,Device.Origin)<1024.0*1024.0)
            { Benefit=100.0+(180-Light)*.25; Purpose=EPurpose::Lighting; }
            if ((Device.Kind==EKind::Door && Device.State==1.f) || Device.Kind==EKind::Platform)
            {
                const FBox End(Device.Bounds.Min+Device.Pos2-Device.Origin,Device.Bounds.Max+Device.Pos2-Device.Origin);
                const FVector Stroke=Device.Pos2-Device.Pos1;
                const bool Reversed=Device.Kind==EKind::Door && (int32(Device.Flags)&1)!=0;
                bool CoversHazard=false;
                // A useful cover is a broad horizontal surface above actual
                // harmful contents, not merely a door with START_OPEN set.
                if (End.GetSize().X>=48 && End.GetSize().Y>=48 && End.GetSize().Z<=64)
                    for (const FVector2D& Sample : {FVector2D(.25,.25),FVector2D(.75,.25),FVector2D(.25,.75),FVector2D(.75,.75),FVector2D(.5,.5)})
                    {
                        FVector Point(End.Min.X+Sample.X*End.GetSize().X,End.Min.Y+Sample.Y*End.GetSize().Y,End.Max.Z-1.0);
                        for (int32 Depth=0; Depth<=128; Depth+=16)
                        {
                            int32 Contents=0; if (!Trace.PointContents(Point-FVector(0,0,Depth),Contents,Error)) return false;
                            if (Contents==-2) break; // A solid floor already covers what lies below it.
                            if (Contents==-4 || Contents==-5) { CoversHazard=true; break; }
                        }
                    }
                if (CoversHazard && FMath::Abs(End.Max.Z-(Origin.Z-24.0))<=64 &&
                    FVector::DistSquared2D(Origin,End.GetClosestPointTo(Origin))<512.0*512.0)
                { Benefit=180; Purpose=EPurpose::HazardCover; Destination=FVector(End.GetCenter().X,End.GetCenter().Y,End.Max.Z-1); }
                const bool Vertical=Stroke.SizeSquared2D()<.01 && FMath::Abs(Stroke.Z)>32;
                const bool Lift=Device.Kind==EKind::Platform || (Vertical && Stroke.Z<0 && Device.Wait>0 &&
                    Device.Bounds.GetSize().X>=48 && Device.Bounds.GetSize().Y>=48);
                if (!Reversed && Lift &&
                    (FMath::Abs(End.Max.Z-(Origin.Z-24.0))<=32 ||
                        (TravelGoal && FMath::Abs(Device.Bounds.Max.Z-(Origin.Z-24.0))<=32 && TravelGoal->Z<Origin.Z-88)))
                { Benefit=150; Purpose=EPurpose::Lift; Destination=FVector(End.GetCenter().X,End.GetCenter().Y,End.Max.Z-1); }
                if (!Reversed && !Lift && Device.Kind==EKind::Door && FVector::DistSquared2D(Origin,Device.Bounds.GetClosestPointTo(Origin))<512.0*512.0)
                { Benefit=55; Purpose=EPurpose::Passage; }
                if (Reversed && !CoversHazard && (Device.Bounds.GetSize().Z>32 || Stroke.SizeSquared2D()>32.0*32.0)) ClosesPassage=true;
            }
            if (Benefit>0 && TravelGoal && !TravelGoal->ContainsNaN())
            {
                // A retained destination gives machinery a purpose. Lighting
                // stays an opportunistic aid; movers gain value when their
                // reachable endpoint lies nearer the intended destination.
                double Remaining=FVector::Distance(Destination,*TravelGoal);
                if (Purpose==EPurpose::Lift)
                {
                    const FVector Deck=FVector(Device.Bounds.GetCenter().X,Device.Bounds.GetCenter().Y,Device.Bounds.Max.Z-1);
                    Remaining=FMath::Min(FVector::Distance(Deck+Device.Pos1-Device.Origin,*TravelGoal),
                        FVector::Distance(Deck+Device.Pos2-Device.Origin,*TravelGoal));
                }
                const double Progress=FMath::Clamp((FVector::Distance(Origin,*TravelGoal)-Remaining)/256.0,-1.0,1.0);
                Benefit*=Purpose==EPurpose::Lighting ? .25 : FMath::Lerp(.35,1.75,(Progress+1.0)*.5);
            }
            const double Score=Benefit/(1.0+FMath::Sqrt(Source.Distance)/256.0+Best.ActionSeconds*.5);
            if (Score>Best.Score) { Best.Score=Score; Best.Benefit=Benefit; Best.Device=Device.Id.Entity;
                Best.DeviceGeneration=Device.Id.Generation; Best.Purpose=Purpose; Best.Destination=Destination; }
        }
        if (!ClosesPassage && Best.Device>0 && Best.Score>0)
        {
            FGoal Current; bool Valid=false,Suppressed=true;
            if (!Snapshot(Server,Best,Current,Valid,Error)) return false;
            if (Valid && !IsSuppressed(Server,Current,Time,Suppressed,Error)) return false;
            if (Valid && !Suppressed) Out.Add(Current);
        }
    }
    Out.Sort([](const FGoal& A,const FGoal& B) { return A.Score>B.Score; });
    return true;
}
