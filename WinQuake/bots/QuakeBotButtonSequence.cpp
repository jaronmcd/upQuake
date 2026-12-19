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
#include "QuakeBotPlatforms.h"
#include "QuakeBotNavigator.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
    bool SequenceWord(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,uint32& Out,FString& Error)
    {
        FQuakeCDefinition Field;
        if (!Server.GetProgram().FindField(Name,Field)) { Error=TEXT("Missing action field"); return false; }
        return Server.GetHost().ReadEntityField(Entity,Field.Offset,1,&Out,Error);
    }
    bool SequenceNumber(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float& Out,FString& Error)
    {
        uint32 Word=0; if (!SequenceWord(Server,Entity,Name,Word,Error)) return false;
        FMemory::Memcpy(&Out,&Word,sizeof(Out)); return FMath::IsFinite(Out);
    }
    bool SequenceText(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FString& Out,FString& Error)
    {
        uint32 Word=0; if (!SequenceWord(Server,Entity,Name,Word,Error) || Word>MAX_int32) return false;
        Out=Server.GetRuntime().GetString(static_cast<int32>(Word)); return true;
    }
    bool SequenceVector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]; float Values[3];
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values)); Out=FVector(Values[0],Values[1],Values[2]);
        return !Out.ContainsNaN() && Out.GetAbsMax()<=MAX_flt;
    }
    FBox SequenceBounds(const FVector& A,const FVector& B)
    {
        FBox Box(ForceInit);
        for (const FVector& P : {A,B}) { Box+=P+FVector(-16,-16,-24); Box+=P+FVector(16,16,32); }
        return Box;
    }
    bool SequenceHoldSafe(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,int32 Button,
        const FVector& Origin,const FQuakeBotActionEffects::FPlan& Effects,bool Brake,
        FQuakeCPlayerCommand& Command,bool& Settled,bool& Safe,FString& Error,const FQuakeCPlayerCommand* Steering=nullptr)
    {
        Safe=false; Settled=false; FVector Velocity,Punch;
        float Flags=0,Move=0,Water=0,Teleport=0,Fix=0;
        if (!SequenceVector(Server,Client,TEXT("velocity"),Velocity,Error) || !SequenceVector(Server,Client,TEXT("punchangle"),Punch,Error) ||
            !SequenceNumber(Server,Client,TEXT("flags"),Flags,Error) || !SequenceNumber(Server,Client,TEXT("movetype"),Move,Error) ||
            !SequenceNumber(Server,Client,TEXT("waterlevel"),Water,Error) || !SequenceNumber(Server,Client,TEXT("teleport_time"),Teleport,Error) ||
            !SequenceNumber(Server,Client,TEXT("fixangle"),Fix,Error)) return false;
        auto Refuse=[&](const TCHAR* Reason,const FVector& Point) {
            if (FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
                UE_LOG(LogTemp,Display,TEXT("Button hold %d refused %s at %s velocity %s flags %.0f"),Button,Reason,*Point.ToString(),*Velocity.ToString(),Flags);
            return true;
        };
        if (Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) || (int32(Flags)&2048) ||
            Move!=3.f || Water>=2.f || Teleport>Server.GetTime() || Fix!=0.f || !Punch.IsNearlyZero(.001))
            return Refuse(TEXT("movement state"),Origin);
        const bool Grounded=(int32(Flags)&512)!=0;
        const auto* Source=Effects.Contracts.FindByPredicate([&](const FQuakeBotActionEffects::FContract& Contract) {
            return Contract.Id.Entity==Button && Contract.Kind==FQuakeBotActionEffects::EKind::Button;
        });
        const FVector Stroke=Source ? Source->Pos2-Source->Pos1 : FVector::ZeroVector;
        // Linked abs bounds add one unit on each side of the physical model.
        const bool FloorButton=Source && Source->Bounds.GetSize().Z>2 && Source->Bounds.GetSize().Z<=18 &&
            Stroke.Z<0 && Stroke.Z>=-16 && Stroke.SizeSquared2D()<.01 &&
            SequenceBounds(Origin,Origin).Intersect(Source->Bounds.ExpandBy(2));
        // The native pusher can briefly clear ONGROUND while this short,
        // downward button lets its rider settle onto the checked world floor.
        // No other airborne action source inherits this exception.
        if (!Grounded && (!FloorButton || Velocity.Z>0))
        {
            if (Source && FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
                UE_LOG(LogTemp,Display,TEXT("Button settling source %d bounds %s / %s stroke %s overlap %d"),Button,
                    *Source->Bounds.Min.ToString(),*Source->Bounds.Max.ToString(),*Stroke.ToString(),
                    SequenceBounds(Origin,Origin).Intersect(Source->Bounds.ExpandBy(2)));
            return Refuse(TEXT("airborne source"),Origin);
        }
        float FrameTime=1.f/72.f; const int32 FrameOffset=Server.GetProgram().FindGlobal(TEXT("frametime"));
        if (FrameOffset!=INDEX_NONE && !Server.GetRuntime().GetFloat(FrameOffset,FrameTime)) return false;
        if (!FMath::IsFinite(FrameTime) || FrameTime<1.f/240.f || FrameTime>.1f) return Refuse(TEXT("frame time"),Origin);
        const float Gravity=FQuakeCvars::Get().GetFloat(TEXT("sv_gravity"));
        if (!FMath::IsFinite(Gravity) || Gravity<0.f || Gravity>4000.f) return Refuse(TEXT("gravity"),Origin);
        const double MaxFall=FMath::Min(256.0,FMath::Sqrt(2.0*Gravity*18.0)+Gravity*FrameTime);
        if (FMath::Abs(Velocity.Z)>(Grounded ? 64.0 : MaxFall)) return Refuse(TEXT("vertical speed"),Origin);
        const double VerticalSpeed=Velocity.Z;
        Velocity.Z=0;
        if (Velocity.SizeSquared()>640.0*640.0) return Refuse(TEXT("speed"),Origin);
        Settled=Grounded && FMath::Abs(VerticalSpeed)<=8 && Velocity.SizeSquared()<=8.0*8.0;
        const FVector Mins(-16,-16,-24),Maxs(16,16,32);
        TArray<FBox> Triggers;
        if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error)) return false;
        bool CorridorClear=true;
        auto Screen=[&](const FVector& From,const FVector& To)->bool {
            FBox Area=SequenceBounds(From,To); const int32 Samples=FMath::Max(1,FMath::CeilToInt(FVector::Dist2D(From,To)/16.0));
            for (int32 I=0; I<=Samples; ++I)
            {
                const FVector Point=FMath::Lerp(From,To,double(I)/Samples); FQuakeCTraceResult Floor; int32 Contents=0;
                if (!Trace.TraceWorldHull(Point+FVector(0,0,2),Point-FVector(0,0,18),Mins,Maxs,Floor,Error) ||
                    !Trace.PointContents(Point-FVector(0,0,23),Contents,Error)) return false;
                if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1 || Floor.PlaneNormal.Z<.7 || Contents!=-1)
                { CorridorClear=false; return Refuse(TEXT("floor"),Point); }
                if (!Trace.PointContents(Floor.EndPosition-FVector(0,0,23),Contents,Error)) return false;
                if (Contents!=-1) { CorridorClear=false; return Refuse(TEXT("landing liquid"),Point); }
                // A short downward button stroke can let the player settle
                // onto the world below it. Screen that vertical space too.
                Area+=Floor.EndPosition+Mins;
            }
            bool Blocked=false;
            if (!Trace.HasSolidEntityInBox(Area,Client,Blocked,Error,Button)) return false;
            const TCHAR* Reason=Blocked ? TEXT("solid") :
                Triggers.ContainsByPredicate([&](const FBox& Box) { return Box.Intersect(Area); }) ? TEXT("trigger") :
                Effects.MoverSweeps.ContainsByPredicate([&](const FBox& Box) { return Box.Intersect(Area); }) ? TEXT("mover sweep") : nullptr;
            if (Reason) { CorridorClear=false; return Refuse(Reason,To); }
            return true;
        };
        if (!Screen(Origin,Origin)) return false;
        if (!CorridorClear) return true;
        // Counter retreat already has its own continuously checked steering.
        // Do not replace that movement with a stop every frame.
        if ((!Brake && !Steering) || (Brake && Settled)) { Safe=true; return true; }
        const auto& Cvars=FQuakeCvars::Get(); FQuakeCUserMoveConfig Config;
        Config.FrameTime=FrameTime; Config.MaxSpeed=Cvars.GetFloat(TEXT("sv_maxspeed")); Config.Friction=Cvars.GetFloat(TEXT("sv_friction"));
        Config.EdgeFriction=Cvars.GetFloat(TEXT("edgefriction")); Config.StopSpeed=Cvars.GetFloat(TEXT("sv_stopspeed"));
        Config.Accelerate=Cvars.GetFloat(TEXT("sv_accelerate"));
        for (float Value : {Config.MaxSpeed,Config.Friction,Config.EdgeFriction,Config.StopSpeed,Config.Accelerate})
            if (!FMath::IsFinite(Value) || Value<0.f || Value>1000.f) return Refuse(TEXT("movement settings"),Origin);
        if (Steering)
        {
            // Counter retreat keeps its useful damped steering, but residual
            // lateral velocity can leave the straight return corridor before
            // that steering takes effect. Screen the actual next native step.
            for (int32 Mode=0; Mode<(FloorButton ? 3 : 1); ++Mode)
            {
                FQuakeCUserMoveInput Input; Input.Velocity=Velocity;
                Input.BodyAngles=Input.ViewAngles=Steering->ViewAngles;
                Input.ForwardMove=Steering->ForwardMove; Input.SideMove=Steering->SideMove; Input.UpMove=Steering->UpMove;
                Input.bOnGround=FloorButton ? Mode!=0 : Grounded; Input.bEdgeDrop=Mode==2;
                if (!FloorButton)
                {
                    const FVector Edge=Origin+Velocity.GetSafeNormal()*16+FVector(0,0,-24); FQuakeCTraceResult EdgeHit;
                    if (!Trace.TraceEntityHull(Edge,Edge-FVector(0,0,34),FVector::ZeroVector,FVector::ZeroVector,1,Client,EdgeHit,Error)) return false;
                    Input.bEdgeDrop=EdgeHit.Fraction==1.f;
                }
                FVector Motion;
                if (!FQuakeCUserMove::Accelerate(Input,Config,Motion,Error)) return false;
                const FVector Next=Origin+Motion*FrameTime; FQuakeCTraceResult Hit;
                if (!Trace.TraceWorldHull(Origin,Next,Mins,Maxs,Hit,Error)) return false;
                if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return Refuse(TEXT("retreat world collision"),Next);
                if (!Screen(Origin,Next)) return false;
                if (!CorridorClear) return true;
            }
            Safe=true; return true;
        }
        FQuakeCPlayerCommand First;
        const int32 Steps=FMath::Clamp(FMath::CeilToInt(.25f/FrameTime),1,18);
        auto InputFor=[&](const FVector& Motion,bool OnGround,bool EdgeDrop,FQuakeCUserMoveInput& Input)->bool
        {
            Input.Velocity=Motion; Input.bOnGround=OnGround; Input.bEdgeDrop=EdgeDrop;
            FVector FrictionVelocity;
            if (!FQuakeCUserMove::Accelerate(Input,Config,FrictionVelocity,Error)) return false;
            const double Speed=FrictionVelocity.Size2D(),Acceleration=Config.Accelerate*FrameTime;
            Input.BodyAngles=Input.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(-Motion.Y,-Motion.X)),0);
            Input.ForwardMove=Acceleration>0 ? float(FMath::Min(double(Config.MaxSpeed),Speed/Acceleration)) : 0.f;
            return true;
        };
        const FVector Edge=Origin+Velocity.GetSafeNormal()*16+FVector(0,0,-24); FQuakeCTraceResult EdgeHit;
        if (!Trace.TraceEntityHull(Edge,Edge-FVector(0,0,34),FVector::ZeroVector,FVector::ZeroVector,1,Client,EdgeHit,Error)) return false;
        FQuakeCUserMoveInput Actual;
        if (!InputFor(Velocity,Grounded,EdgeHit.Fraction==1.f,Actual)) return false;
        First.ViewAngles=Actual.ViewAngles; First.ForwardMove=Actual.ForwardMove;
        // Reobserve before every command. During floor-button settling, bound
        // both landing friction outcomes and air motion, including any small
        // reversal if landing adds friction before this first command runs.
        // Later commands cancel each observed speed without overshooting; the
        // air path bounds forward travel and the two ground paths its reversal.
        for (int32 Mode=0; Mode<(FloorButton ? 3 : 1); ++Mode)
        {
            FVector Position=Origin,Motion=Velocity; bool Stopped=false;
            for (int32 Step=0; Step<Steps; ++Step)
            {
                FQuakeCUserMoveInput Input;
                const bool OnGround=FloorButton ? Mode!=0 : Grounded;
                bool EdgeDrop=Mode==2;
                if (!FloorButton)
                {
                    const FVector AtEdge=Position+Motion.GetSafeNormal()*16+FVector(0,0,-24);
                    if (!Trace.TraceEntityHull(AtEdge,AtEdge-FVector(0,0,34),FVector::ZeroVector,FVector::ZeroVector,1,Client,EdgeHit,Error)) return false;
                    EdgeDrop=EdgeHit.Fraction==1.f;
                }
                if (!InputFor(Motion,OnGround,EdgeDrop,Input)) return false;
                if (Step==0) { Input.ViewAngles=Input.BodyAngles=First.ViewAngles; Input.ForwardMove=First.ForwardMove; }
                if (!FQuakeCUserMove::Accelerate(Input,Config,Motion,Error)) return false;
                const FVector Next=Position+Motion*FrameTime; FQuakeCTraceResult Hit;
                if (!Trace.TraceWorldHull(Position,Next,Mins,Maxs,Hit,Error)) return false;
                if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return Refuse(TEXT("braking world collision"),Next);
                if (!Screen(Position,Next)) return false;
                if (!CorridorClear) return true;
                Position=Next;
                if (FVector::DistSquared2D(Position,Origin)>128.0*128.0) return Refuse(TEXT("braking distance"),Position);
                if (Motion.SizeSquared2D()<=8.0*8.0) { Stopped=true; break; }
            }
            if (!Stopped) return Refuse(TEXT("braking horizon"),Position);
        }
        Command=First; Safe=true; return true;
    }
}

bool FQuakeBotButtons::HasSequenceSource(FQuakeCServer& Server,int32 Device,int32 Client,bool& bFound,FString& Error)
{
    bFound=false; Error.Reset(); auto& Host=Server.GetHost(); int32 Examined=0;
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount() && Examined<32; ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        FString Class; if (!SequenceText(Server,Entity,TEXT("classname"),Class,Error)) return false;
        if (Class!=TEXT("func_button")) continue;
        ++Examined; FQuakeBotActionEffects::FPlan Effects; bool Supported=false;
        if (!FQuakeBotActionEffects::Capture(Server,Entity,Device,Client,Effects,Supported,Error)) return false;
        if (Supported && Effects.bRelevantDesiredDevice) { bFound=true; return true; }
    }
    return true;
}

bool FQuakeBotButtons::PlanControl(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
    int32 Source,int32 Device,int32 Client,const FVector& Origin,float Time,bool& bFound,FString& Error)
{
    Reset(); bSucceeded=false; bFound=false; Error.Reset();
    if (&Trace.GetServer()!=&Server || Client<=0 || Client>Server.GetMaxClients() ||
        Source<=Server.GetMaxClients() || Device<=Server.GetMaxClients() || !Server.GetHost().IsAlive(Source) || !Server.GetHost().IsAlive(Device) ||
        !FMath::IsFinite(Time) || Origin.ContainsNaN()) return true;
    Door=Device; DoorGeneration=Server.GetHost().GetEntityGeneration(Device); RequiredSource=Source;
    RequiredSourceGeneration=Server.GetHost().GetEntityGeneration(Source);
    DependencyAncestors.Add({Door,DoorGeneration});
    ContactTrace=&Trace; ContactClient=Client; SequenceStart=Time; bSequence=true; bReturnToApproach=true;
    if (!SelectSequenceStep(Server,Navigator,Origin,Time,bFound,Error)) { Reset(); return false; }
    if (!bFound) Reset();
    return true;
}

bool FQuakeBotButtons::StartSequence(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
    int32 Device,int32 Client,const FVector& Origin,const FVector& Boarding,float Time,bool bPlatform,bool& bFound,FString& Error,
    TConstArrayView<FQuakeBotActionEffects::FIdentity> Ancestors,int32* DependencyBudget)
{
    Reset(); bSucceeded=false; bFound=false; Error.Reset(); auto& Host=Server.GetHost();
    if (Client<=0 || Client>Server.GetMaxClients() || !FMath::IsFinite(Time) || Origin.ContainsNaN() || Boarding.ContainsNaN())
    { Error=TEXT("Invalid bot action sequence request"); return false; }
    if (&Trace.GetServer()!=&Server || Device<=Server.GetMaxClients() || !Host.IsAlive(Device)) return true;
    FString Class; float State=0; FVector Velocity;
    if (!SequenceText(Server,Device,TEXT("classname"),Class,Error) || !SequenceNumber(Server,Device,TEXT("state"),State,Error) ||
        !SequenceVector(Server,Device,TEXT("velocity"),Velocity,Error)) return false;
    if (Velocity.SizeSquared()>.01) return true;
    if (bPlatform)
    {
        if (!QuakeBotDevices::IsPlat(Class) || State!=2.f) return true;
    }
    else
    {
        if (!QuakeBotDevices::IsDoor(Class) || State!=1.f) return true;
        int32 Master=0; bool Linked=false;
        if (!ResolveDoorOwner(Server,Device,Master,Linked,Error)) return false;
        if (!Linked) return true;
        int32 Leaf=Master;
        do
        {
            float Flags=0; uint32 Next=0;
            if (!SequenceNumber(Server,Leaf,TEXT("spawnflags"),Flags,Error) || !SequenceWord(Server,Leaf,TEXT("enemy"),Next,Error)) return false;
            // This entry point requests a gate opening. Deliberate trigger
            // effects may use swapped tracks to close a trap instead.
            if (Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) || (int32(Flags)&33)!=0) return true;
            Leaf=static_cast<int32>(Next);
        } while (Leaf!=Master);
        Device=Master;
    }
    const uint64 Generation=Host.GetEntityGeneration(Device);
    if (Ancestors.Num()>=4 || Ancestors.ContainsByPredicate([&](const auto& Id) {
        return Id.Entity==Device && Id.Generation==Generation;
    })) return true;
    DependencyAncestors.Append(Ancestors.GetData(),Ancestors.Num());
    DependencyAncestors.Add({Device,Generation});
    Door=Device; DoorGeneration=Generation; ContactTrace=&Trace; ContactClient=Client;
    bPlatformAction=bPlatform; SequenceBoarding=Boarding; SequenceStart=Time; bSequence=true;
    if (!SelectSequenceStep(Server,Navigator,Origin,Time,bFound,Error,DependencyBudget)) { Reset(); return false; }
    if (!bFound) Reset();
    return true;
}

bool FQuakeBotButtons::PlanPrerequisite(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,
    const FVector& Approach,const FQuakeBotActionEffects::FPlan& Effects,float Time,int32& Budget,bool& bFound,FString& Error)
{
    bFound=false;
    if (Budget<=0 || DependencyAncestors.Num()>=4 || !ContactTrace) return true;
    --Budget;
    int32 BlockingDoor=INDEX_NONE;
    bool FoundDoor=false;
    if (!Navigator.FindDoorAction(Origin,Approach,*ContactTrace,BlockingDoor,FoundDoor,Error)) return false;
    if (!FoundDoor) return true;
    const uint64 Generation=Server.GetHost().GetEntityGeneration(BlockingDoor);
    if (DependencyAncestors.ContainsByPredicate([&](const auto& Id) {
        return Id.Entity==BlockingDoor && Id.Generation==Generation;
    })) return true;
    auto Child=MakeUnique<FQuakeBotButtons>();
    if (!Child->StartSequence(Server,*ContactTrace,Navigator,BlockingDoor,ContactClient,Origin,FVector::ZeroVector,
        Time,false,bFound,Error,DependencyAncestors,&Budget)) return false;
    if (!bFound) return true;
    // This source remains a parent task. The child installs only its own live
    // approach, and completion must revalidate this source and all its effects.
    SuspendedEffects=Effects;
    Prerequisite=MoveTemp(Child);
    return true;
}

bool FQuakeBotButtons::AdvancePrerequisite(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,
    int32 WaterLevel,float Time,FQuakeCPlayerCommand& Command,FString& Error)
{
    Command.ForwardMove=Command.SideMove=Command.UpMove=0.f;
    Command.bAttack=Command.bJump=false;
    Command.Impulse=0;
    auto& Host=Server.GetHost();
    if (!ContactTrace || &ContactTrace->GetServer()!=&Server || !FMath::IsFinite(Time) || Time<SequenceStart ||
        Time-SequenceStart>90.f || !Host.IsAlive(Door) || Host.GetEntityGeneration(Door)!=DoorGeneration ||
        (RequiredSource>0 && (!Host.IsAlive(RequiredSource) || Host.GetEntityGeneration(RequiredSource)!=RequiredSourceGeneration)))
    {
        Reset();
        return true;
    }
    if (!Prerequisite->Advance(Server,Navigator,Origin,WaterLevel,Time,Command,Error)) return false;
    if (Prerequisite->IsActive()) return true;
    const bool Completed=Prerequisite->Succeeded();
    Prerequisite.Reset();
    Command.ForwardMove=Command.SideMove=Command.UpMove=0.f;
    Command.bAttack=Command.bJump=false;
    Command.Impulse=0;
    if (!Completed)
    {
        Reset();
        return true;
    }
    FQuakeBotActionEffects::FObservation Observation;
    if (!FQuakeBotActionEffects::Observe(Server,SuspendedEffects,false,Observation,Error)) return false;
    SuspendedEffects=FQuakeBotActionEffects::FPlan{};
    if (Observation.Status==FQuakeBotActionEffects::EStatus::Invalid)
    {
        Reset();
        return true;
    }
    if (Observation.Status==FQuakeBotActionEffects::EStatus::Complete)
    {
        bSucceeded=true;
        Reset();
        return true;
    }
    bool Found=false;
    if (!SelectSequenceStep(Server,Navigator,Origin,Time,Found,Error)) return false;
    if (!Found) Reset();
    return true;
}

bool FQuakeBotButtons::SelectSequenceStep(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,
    const FVector& Origin,float Time,bool& bFound,FString& Error,int32* DependencyBudget)
{
    bFound=false;
    if (!ContactTrace || SequenceUsed.Num()>=8 || Time<SequenceStart || Time-SequenceStart>90.f) return true;
    int32 LocalBudget=12;
    int32& RemainingDependencies=DependencyBudget ? *DependencyBudget : LocalBudget;
    auto& Host=Server.GetHost();
    struct FCandidate { int32 Entity=0; double Distance=0; FBox Bounds=FBox(ForceInit); };
    struct FDependencyCandidate
    {
        FVector Approach=FVector::ZeroVector;
        FQuakeBotActionEffects::FPlan Effects;
    };
    TArray<FCandidate> Candidates;
    TArray<FDependencyCandidate> Dependencies;
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (RequiredSource>0 && SequenceUsed.IsEmpty() && Entity!=RequiredSource) continue;
        if (!Host.IsAlive(Entity) || SequenceUsed.ContainsByPredicate([&](const FQuakeBotActionEffects::FIdentity& Id) {
            return Id.Entity==Entity && Id.Generation==Host.GetEntityGeneration(Entity);
        })) continue;
        FString Class; if (!SequenceText(Server,Entity,TEXT("classname"),Class,Error)) return false;
        if (Class!=TEXT("func_button")) continue;
        float State=0; FVector Min,Max,Velocity;
        if (!SequenceNumber(Server,Entity,TEXT("state"),State,Error) || !SequenceVector(Server,Entity,TEXT("velocity"),Velocity,Error) ||
            !SequenceVector(Server,Entity,TEXT("absmin"),Min,Error) || !SequenceVector(Server,Entity,TEXT("absmax"),Max,Error)) return false;
        if (State!=1.f || Velocity.SizeSquared()>.01 || Min.X>Max.X || Min.Y>Max.Y || Min.Z>Max.Z) continue;
        const double Distance=FVector::DistSquared(Origin,(Min+Max)*.5);
        if (Distance<=2048.0*2048.0) Candidates.Add({Entity,Distance,FBox(Min,Max)});
    }
    Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Distance<B.Distance; });
    // Refused approach and return-path probes must preserve the caller's
    // route, which may still own an immediately blocked door to recover.
    FQuakeBotNavigator Probe(Navigator);
    for (int32 Index=0; Index<FMath::Min(32,Candidates.Num()); ++Index)
    {
        const auto& Candidate=Candidates[Index]; FQuakeBotActionEffects::FPlan Effects; bool Supported=false;
        if (!FQuakeBotActionEffects::Capture(Server,Candidate.Entity,Door,ContactClient,Effects,Supported,Error)) return false;
        if (!Supported || !Effects.bRelevantDesiredDevice) continue;
        const auto* Source=Effects.Contracts.FindByPredicate([&](const FQuakeBotActionEffects::FContract& Contract) {
            return Contract.Id.Entity==Candidate.Entity;
        });
        if (!Source) continue;
        const FVector Center=Candidate.Bounds.GetCenter(),Extent=Candidate.Bounds.GetExtent();
        const FVector Offsets[4]={FVector(Extent.X+24,0,0),FVector(-Extent.X-24,0,0),FVector(0,Extent.Y+24,0),FVector(0,-Extent.Y-24,0)};
        for (const FVector& Offset : Offsets)
        {
            // Linked abs bounds include two units of relink padding.
            const bool FloorButton=Candidate.Bounds.GetSize().Z>2 && Candidate.Bounds.GetSize().Z<=18 &&
                Source->Pos2.Z<Source->Pos1.Z && Source->Pos2.Z-Source->Pos1.Z>=-16 &&
                (Source->Pos2-Source->Pos1).SizeSquared2D()<.01;
            const FVector Above=Center+Offset+FVector(0,0,FloorButton ? Extent.Z+26 : 16); FQuakeCTraceResult Floor;
            if (!ContactTrace->TraceWorldHull(Above,Above-FVector(0,0,192),FVector(-16,-16,-24),FVector(16,16,32),Floor,Error)) return false;
            if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1.f || Floor.PlaneNormal.Z<.7) continue;
            // A short horizontal button can project out toward the player.
            // Require room to stand through its full stroke on the same floor.
            const FVector Stroke=Source->Pos2-Source->Pos1;
            const bool Pushes=FVector::DotProduct(Stroke,Floor.EndPosition-Center)>.01;
            if (Pushes && (FMath::Abs(Stroke.Z)>.01 || Stroke.Size2D()>16.)) continue;
            bool Safe=false;
            if (!CheckGroundContact(Server,*ContactTrace,ContactClient,Candidate.Entity,Floor.EndPosition,Center,Safe,Error)) return false;
            if (!Safe) continue;
            FQuakeCTraceResult Contact;
            if (!ContactTrace->TraceEntityHull(Floor.EndPosition,FVector(Center.X,Center.Y,Floor.EndPosition.Z),
                FVector(-16,-16,-24),FVector(16,16,32),0,ContactClient,Contact,Error)) return false;
            if (Pushes)
            {
                if (Contact.HitEntity!=Candidate.Entity) continue;
                const FVector Back=Contact.EndPosition+Stroke;
                if (!CheckGroundContact(Server,*ContactTrace,ContactClient,Candidate.Entity,Contact.EndPosition,Back,Safe,Error)) return false;
                if (!Safe) continue;
            }
            FBox Area=SequenceBounds(Floor.EndPosition,Contact.EndPosition);
            if (Pushes) Area+=SequenceBounds(Contact.EndPosition,Contact.EndPosition+Stroke);
            if (Effects.MoverSweeps.ContainsByPredicate([&](const FBox& Sweep) { return Sweep.Intersect(Area); })) continue;
            FString Ignored; const FVector Approach=Floor.EndPosition-FVector(0,0,24);
            if (!Probe.SetGoalNear(Origin,Approach,*ContactTrace,Ignored))
            {
                if (Dependencies.Num()<RemainingDependencies && !Dependencies.ContainsByPredicate([&](const FDependencyCandidate& Old) {
                    return Old.Effects.Source.Entity==Candidate.Entity && Old.Approach.Equals(Approach,8.0);
                })) Dependencies.Add({Approach,Effects});
                continue;
            }
            if (!Probe.SetGoalNear(Floor.EndPosition,bPlatformAction ? SequenceBoarding : Origin-FVector(0,0,24),*ContactTrace,Ignored) ||
                !Navigator.SetGoalNear(Origin,Approach,*ContactTrace,Ignored)) continue;
            Button=Candidate.Entity; ButtonGeneration=Host.GetEntityGeneration(Button); ContactButtonBounds=Candidate.Bounds;
            SequenceEffects=MoveTemp(Effects); SequenceApproach=Floor.EndPosition; StartTime=Time; SequenceCommittedTime=0;
            bApproached=false; bContactButtonMoving=false; bSequenceProgress=false; bFound=true;
            return true;
        }
    }
    // A different face or supported button may be directly reachable. Exhaust
    // those approaches before spending movement on another mechanism.
    for (const FDependencyCandidate& Dependency : Dependencies)
    {
        bool FoundDependency=false;
        if (!PlanPrerequisite(Server,Navigator,Origin,Dependency.Approach,Dependency.Effects,Time,
            RemainingDependencies,FoundDependency,Error)) return false;
        if (FoundDependency) { bFound=true; return true; }
        if (RemainingDependencies<=0) break;
    }
    return true;
}

bool FQuakeBotButtons::AdvanceSequence(FQuakeCServer& Server,FQuakeBotNavigator& Navigator,const FVector& Origin,int32 WaterLevel,
    float Time,FQuakeCPlayerCommand& Command,FString& Error)
{
    auto& Host=Server.GetHost();
    Command.ForwardMove=Command.SideMove=Command.UpMove=0; Command.bJump=false;
    if (!ContactTrace || &ContactTrace->GetServer()!=&Server || !Host.IsAlive(Door) || Host.GetEntityGeneration(Door)!=DoorGeneration ||
        !Host.IsAlive(Button) || Host.GetEntityGeneration(Button)!=ButtonGeneration || !FMath::IsFinite(Time) ||
        Time<StartTime || (!bContactButtonMoving && Time-StartTime>15.f) ||
        (bContactButtonMoving && Time-SequenceCommittedTime>15.f+SequenceEffects.DelayBudget) ||
        Time-SequenceStart>90.f || (bApproached && WaterLevel>=2))
    { Reset(); return true; }
    FVector Min,Max; float State=0;
    if (!SequenceVector(Server,Button,TEXT("absmin"),Min,Error) || !SequenceVector(Server,Button,TEXT("absmax"),Max,Error) ||
        !SequenceNumber(Server,Button,TEXT("state"),State,Error)) return false;
    if (!bContactButtonMoving && (State!=1.f || !Min.Equals(ContactButtonBounds.Min,1.f) || !Max.Equals(ContactButtonBounds.Max,1.f)))
    {
        // Native movement can touch the selected brush before the navigator
        // declares its approach complete. Actual checked contact is the
        // activation witness; route-phase bookkeeping is not that witness.
        if (!SequenceBounds(Origin,Origin).Intersect(ContactButtonBounds.ExpandBy(2))) { Reset(); return true; }
        // Effects validates the source's exact native track below, then the
        // hold proof screens this body and its floor. A second prospective
        // contact walk rejects valid step-up frames on a downward button.
        bApproached=true; bContactButtonMoving=true; SequenceCommittedTime=Time;
    }
    FQuakeBotActionEffects::FObservation Observation;
    if (!FQuakeBotActionEffects::Observe(Server,SequenceEffects,bContactButtonMoving,Observation,Error)) return false;
    if (Observation.Status==FQuakeBotActionEffects::EStatus::Invalid) { Reset(); return true; }
    if (bContactButtonMoving)
    {
        // Screen before reporting completion as well as while waiting. A new
        // hazard on the effect's completion frame must not bypass this check.
        const bool RetiringCounter=(bReturnToApproach && Observation.Status==FQuakeBotActionEffects::EStatus::Complete) ||
            (Observation.Status!=FQuakeBotActionEffects::EStatus::Complete &&
                (bSequenceProgress || (Observation.Status==FQuakeBotActionEffects::EStatus::Progress && !Observation.bPendingDelay)));
        bool Safe=false,Settled=false;
        if (!SequenceHoldSafe(Server,*ContactTrace,ContactClient,Button,Origin,SequenceEffects,!RetiringCounter,Command,Settled,Safe,Error)) return false;
        if (!Safe)
        {
            if (FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
                UE_LOG(LogTemp,Display,TEXT("Button sequence %d rejected live hold at %s"),Button,*Origin.ToString());
            Reset(); return true;
        }
        if (!RetiringCounter && !Settled) return true;
    }
    const bool CompletedControl=bContactButtonMoving && Observation.Status==FQuakeBotActionEffects::EStatus::Complete;
    if (CompletedControl && !bReturnToApproach)
    { bSucceeded=true; Reset(); Command.ForwardMove=Command.SideMove=Command.UpMove=0; return true; }
    if (bContactButtonMoving && Observation.Status==FQuakeBotActionEffects::EStatus::Progress && !Observation.bPendingDelay)
        bSequenceProgress=true;
    if (bSequenceProgress || (CompletedControl && bReturnToApproach))
    {
        // Keep the desired door while satisfying a counter's next input. A
        // distinct verified button is selected only after actual decrement.
        bool Safe=false;
        if (!CheckGroundContact(Server,*ContactTrace,ContactClient,Button,Origin,SequenceApproach,Safe,Error)) return false;
        if (!Safe || SequenceEffects.MoverSweeps.ContainsByPredicate([&](const FBox& Box) {
            return Box.Intersect(SequenceBounds(Origin,SequenceApproach));
        })) { Reset(); return true; }
        const FVector Back(SequenceApproach.X-Origin.X,SequenceApproach.Y-Origin.Y,0); FVector Velocity;
        if (!SequenceVector(Server,ContactClient,TEXT("velocity"),Velocity,Error)) return false;
        Velocity.Z=0;
        if (Back.SizeSquared()>8.0*8.0 || Velocity.SizeSquared()>8.0*8.0)
        {
            const double Limit=FVector::DotProduct(Back,Velocity)<0 ? 320.0 : 120.0;
            const FVector Wish=(Back*8.0-Velocity*.75).GetClampedToMaxSize(Limit);
            if (!Wish.IsNearlyZero())
            {
                Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Wish.Y,Wish.X)),0);
                Command.ForwardMove=float(Wish.Size());
            }
            bool Settled=false; FQuakeCPlayerCommand Checked=Command;
            if (!SequenceHoldSafe(Server,*ContactTrace,ContactClient,Button,Origin,SequenceEffects,false,Command,Settled,Safe,Error,&Checked)) return false;
            if (!Safe) { Reset(); Command.ForwardMove=Command.SideMove=Command.UpMove=0; return true; }
            return true;
        }
        if (CompletedControl) { bSucceeded=true; Reset(); Command.ForwardMove=Command.SideMove=Command.UpMove=0; return true; }
        SequenceUsed.Add({Button,ButtonGeneration}); bool Found=false;
        if (!SelectSequenceStep(Server,Navigator,Origin,Time,Found,Error)) return false;
        if (!Found) Reset();
        Command.ForwardMove=Command.SideMove=Command.UpMove=0; return true;
    }
    if (bContactButtonMoving)
    {
        Command.ForwardMove=Command.SideMove=Command.UpMove=0; return true;
    }
    if (!bApproached)
    {
        bool Arrived=false; if (!Navigator.Advance(Origin,Command,Arrived,Error)) return false;
        if (Navigator.IsRouteBlocked()) { Reset(); return true; }
        if (!Arrived) { Navigator.SteerSwimming(Origin,WaterLevel,Command); return true; }
        bApproached=true;
    }
    const FVector Center=(Min+Max)*.5; bool Safe=false;
    if (!CheckGroundContact(Server,*ContactTrace,ContactClient,Button,Origin,Center,Safe,Error)) return false;
    if (!Safe || SequenceEffects.MoverSweeps.ContainsByPredicate([&](const FBox& Box) { return Box.Intersect(SequenceBounds(Origin,SequenceApproach)); }))
    { Reset(); return true; }
    const FVector Direction=Center-Origin;
    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X)),0);
    Command.ForwardMove=100.f; Command.SideMove=Command.UpMove=0; return true;
}
