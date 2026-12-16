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
#include "QuakeBotTriggerAction.h"
#include "QuakeBotNavigator.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCPlayerWalk.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    bool Word(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,uint32& Out,FString& Error)
    {
        FQuakeCDefinition Field;
        return Server.GetProgram().FindField(Name,Field) && Server.GetHost().ReadEntityField(Entity,Field.Offset,1,&Out,Error);
    }
    bool Text(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FString& Out,FString& Error)
    {
        uint32 Value=0; if (!Word(Server,Entity,Name,Value,Error) || Value>MAX_int32) return false;
        Out=Server.GetRuntime().GetString(static_cast<int32>(Value)); return true;
    }
    bool Vector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    {
        FQuakeCDefinition Field; uint32 W[3]; float V[3];
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,3,W,Error)) return false;
        FMemory::Memcpy(V,W,sizeof(V)); Out=FVector(V[0],V[1],V[2]); return !Out.ContainsNaN();
    }
    bool Number(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float& Out,FString& Error)
    {
        uint32 Value=0; if (!Word(Server,Entity,Name,Value,Error)) return false;
        FMemory::Memcpy(&Out,&Value,sizeof(Out)); return FMath::IsFinite(Out);
    }
    struct FEntryWorld : IQuakeCPlayerWalkWorld
    {
        explicit FEntryWorld(const FQuakeCHullTrace& InTrace) : Trace(InTrace) {}
        bool Sweep(const FQuakeCPlayerWalkState& State,const FVector& End,int32,FQuakeCTraceResult& Out,FString& Error) override
        {
            if (!Trace.TraceWorldHull(State.Origin,End,State.Mins,State.Maxs,Out,Error)) return false;
            Sweeps.Emplace(State.Origin,Out.EndPosition); return true;
        }
        bool Impact(FQuakeCPlayerWalkState&,int32,FString&) override { return true; }
        bool Relink(FQuakeCPlayerWalkState&,FString&) override { return true; }
        bool IsBsp(int32 Entity,bool& Out,FString&) override { Out=Entity==0; return true; }
        const FQuakeCHullTrace& Trace;
        TArray<TPair<FVector,FVector>> Sweeps;
    };
    // Ordinary navigation may arrive while still falling and carrying speed.
    // Before a precise touch, prove a complete native stop/landing/alignment
    // from the real state. No trigger is exempt during this preparation.
    bool PrepareEntry(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,const FVector& Origin,
        const FVector& Goal,const FQuakeBotActionEffects::FPlan& Effects,FQuakeCPlayerCommand& Command,
        bool& Ready,bool& Safe,FString& Error)
    {
        Ready=Safe=false; FQuakeCPlayerWalkState State; FVector Punch;
        float Flags=0,Move=0,Water=0,Fix=0,Teleport=0,Health=0;
        if (!Vector(Server,Client,TEXT("velocity"),State.Velocity,Error) || !Vector(Server,Client,TEXT("punchangle"),Punch,Error) ||
            !Number(Server,Client,TEXT("flags"),Flags,Error) || !Number(Server,Client,TEXT("movetype"),Move,Error) ||
            !Number(Server,Client,TEXT("waterlevel"),Water,Error) || !Number(Server,Client,TEXT("fixangle"),Fix,Error) ||
            !Number(Server,Client,TEXT("teleport_time"),Teleport,Error) || !Number(Server,Client,TEXT("health"),Health,Error)) return false;
        if (Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) || (int32(Flags)&2048) || Move!=3 || Water!=0 ||
            Fix!=0 || Teleport>Server.GetTime() || Health<=0 || !Punch.IsNearlyZero(.001) ||
            State.Velocity.SizeSquared2D()>640.0*640.0 || FMath::Abs(State.Velocity.Z)>400.f ||
            FVector::DistSquared2D(Origin,Goal)>96.0*96.0 || FMath::Abs(Origin.Z-Goal.Z)>64) return true;
        State.Entity=Client; State.Origin=Origin; State.Flags=int32(Flags);
        TArray<FBox> Triggers,Solids;
        if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error) || !Trace.CaptureSolidBounds(Client,Solids,Error)) return false;
        bool Clear=true;
        const auto Screen=[&](const FVector& A,const FVector& B)->bool {
            FBox Box(ForceInit);
            for (const FVector& P : {A,B}) { Box+=P+State.Mins; Box+=P+State.Maxs; }
            if (Triggers.ContainsByPredicate([&](const FBox& Obstacle) { return Obstacle.Intersect(Box); }) ||
                Solids.ContainsByPredicate([&](const FBox& Obstacle) { return Obstacle.Intersect(Box); }) ||
                Effects.MoverSweeps.ContainsByPredicate([&](const FBox& Obstacle) { return Obstacle.Intersect(Box); }))
            { Clear=false; return true; }
            const int32 Samples=FMath::Max(1,FMath::CeilToInt(FVector::Dist(A,B)/8.0));
            for (int32 I=0; I<=Samples; ++I)
            {
                int32 Contents=0;
                if (!Trace.PointContents(FMath::Lerp(A,B,double(I)/Samples)-FVector(0,0,23),Contents,Error)) return false;
                if (Contents== -3 || Contents== -4 || Contents== -5) { Clear=false; return true; }
            }
            return true;
        };
        FQuakeCTraceResult Initial;
        if (!Trace.TraceWorldHull(Origin,Origin,State.Mins,State.Maxs,Initial,Error) || !Screen(Origin,Origin)) return false;
        if (Initial.bStartSolid || Initial.bAllSolid || !Clear) return true;
        const auto Settled=[&]() { return (State.Flags&512)!=0 && State.GroundEntity==0 &&
            FVector::DistSquared2D(State.Origin,Goal)<=4.0*4.0 && FMath::Abs(State.Origin.Z-Goal.Z)<=8.25 &&
            State.Velocity.SizeSquared2D()<=8.0*8.0 && FMath::Abs(State.Velocity.Z)<=8.0; };
        Ready=Settled(); if (Ready) { Safe=true; return true; }
        float FrameTime=1.f/72.f; const int32 FrameOffset=Server.GetProgram().FindGlobal(TEXT("frametime"));
        if (FrameOffset!=INDEX_NONE && !Server.GetRuntime().GetFloat(FrameOffset,FrameTime)) return false;
        if (!FMath::IsFinite(FrameTime) || FrameTime<1.f/240.f || FrameTime>.1f) return true;
        const auto& Cvars=FQuakeCvars::Get(); FQuakeCUserMoveConfig Config;
        Config.FrameTime=FrameTime; Config.MaxSpeed=Cvars.GetFloat(TEXT("sv_maxspeed")); Config.Friction=Cvars.GetFloat(TEXT("sv_friction"));
        Config.EdgeFriction=Cvars.GetFloat(TEXT("edgefriction")); Config.StopSpeed=Cvars.GetFloat(TEXT("sv_stopspeed"));
        Config.Accelerate=Cvars.GetFloat(TEXT("sv_accelerate"));
        const float Gravity=Cvars.GetFloat(TEXT("sv_gravity")),MaximumVelocity=Cvars.GetFloat(TEXT("sv_maxvelocity")),NoStep=Cvars.GetFloat(TEXT("sv_nostep"));
        float GravityScale=1.f; FQuakeCDefinition GravityField;
        if (Server.GetProgram().FindField(TEXT("gravity"),GravityField))
        {
            if (!Number(Server,Client,TEXT("gravity"),GravityScale,Error)) return false;
            if (GravityScale==0.f) GravityScale=1.f;
        }
        for (float Value : {Config.MaxSpeed,Config.Friction,Config.EdgeFriction,Config.StopSpeed,Config.Accelerate,Gravity,GravityScale,MaximumVelocity,NoStep})
            if (!FMath::IsFinite(Value) || Value<0.f) return true;
        const double EffectiveGravity=double(Gravity)*GravityScale;
        if (Config.MaxSpeed>640 || Config.Friction>100 || Config.EdgeFriction>16 || Config.StopSpeed>1000 || Config.Accelerate>100 ||
            Gravity>4000 || !FMath::IsFinite(EffectiveGravity) || EffectiveGravity>4000 || MaximumVelocity>10000) return true;
        FEntryWorld World(Trace); FQuakeCPlayerCommand First;
        const int32 Frames=FMath::Clamp(FMath::CeilToInt(2.f/FrameTime),1,144);
        for (int32 Frame=0; Frame<Frames; ++Frame)
        {
            FQuakeCUserMoveInput Input; Input.Velocity=State.Velocity; Input.bOnGround=(State.Flags&512)!=0;
            const FVector Motion(State.Velocity.X,State.Velocity.Y,0),Delta(Goal.X-State.Origin.X,Goal.Y-State.Origin.Y,0);
            if (Input.bOnGround && !Motion.IsNearlyZero())
            {
                const FVector Edge=State.Origin+Motion.GetSafeNormal()*16+FVector(0,0,-24); FQuakeCTraceResult Hit;
                if (!Trace.TraceEntityHull(Edge,Edge-FVector(0,0,34),FVector::ZeroVector,FVector::ZeroVector,1,Client,Hit,Error)) return false;
                Input.bEdgeDrop=Hit.Fraction==1.f;
            }
            FVector Wish;
            if (!Input.bOnGround || Motion.SizeSquared()>40.0*40.0)
            {
                FVector Slowed;
                if (!FQuakeCUserMove::Accelerate(Input,Config,Slowed,Error)) return false;
                const double Acceleration=Config.Accelerate*FrameTime;
                Wish=-Motion.GetSafeNormal()*(Acceleration>0 ? FMath::Min(double(Config.MaxSpeed),Slowed.Size2D()/Acceleration) : 0.0);
            }
            else Wish=(Delta*8.0-Motion*.75).GetClampedToMaxSize(120.0);
            Input.BodyAngles=Input.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Wish.Y,Wish.X)),0);
            Input.ForwardMove=float(Wish.Size());
            if (Frame==0) { First.ViewAngles=Input.ViewAngles; First.ForwardMove=Input.ForwardMove; }
            if (!FQuakeCUserMove::Accelerate(Input,Config,State.Velocity,Error)) return false;
            // Native CheckVelocity runs after client acceleration, before
            // MovePlayer adds the optional per-entity gravity acceleration.
            for (int32 Axis=0; Axis<3; ++Axis) State.Velocity[Axis]=FMath::Clamp(State.Velocity[Axis],-double(MaximumVelocity),double(MaximumVelocity));
            State.Velocity.Z-=EffectiveGravity*FrameTime;
            World.Sweeps.Reset();
            State.ViewAngles=Input.ViewAngles;
            if (!FQuakeCPlayerWalk::WalkMove(State,FrameTime,NoStep!=0,World,Error)) return false;
            for (const auto& Sweep : World.Sweeps)
            { if (!Screen(Sweep.Key,Sweep.Value)) return false; if (!Clear) return true; }
            if (FVector::DistSquared2D(State.Origin,Goal)>96.0*96.0 || FMath::Abs(State.Origin.Z-Goal.Z)>64) return true;
            if (Settled()) { Command=First; Safe=true; return true; }
        }
        return true;
    }
}

bool FQuakeBotTriggerAction::Valid(FQuakeCServer& Server,FString& Error,bool bAllowInactive) const
{
    auto& Host=Server.GetHost(); if (!Host.IsAlive(Trigger) || Host.GetEntityGeneration(Trigger)!=Generation) return false;
    FString Class,CurrentTarget,KillTarget; uint32 Touch=0,SolidWord=0; float Solid=0; FVector Min,Max;
    if (!Text(Server,Trigger,TEXT("classname"),Class,Error) || !Text(Server,Trigger,TEXT("target"),CurrentTarget,Error) ||
        !Text(Server,Trigger,TEXT("killtarget"),KillTarget,Error) || !Word(Server,Trigger,TEXT("touch"),Touch,Error) ||
        !Word(Server,Trigger,TEXT("solid"),SolidWord,Error) || !Vector(Server,Trigger,TEXT("absmin"),Min,Error) ||
        !Vector(Server,Trigger,TEXT("absmax"),Max,Error)) return false;
    FMemory::Memcpy(&Solid,&SolidWord,sizeof(Solid));
    const int32 MultiTouch=Server.GetProgram().FindFunction(TEXT("multi_touch")),NullTouch=Server.GetProgram().FindFunction(TEXT("SUB_Null"));
    if (Class!=TEXT("trigger_once") || CurrentTarget!=Target || Target.IsEmpty() || !KillTarget.IsEmpty() || Solid!=1.f ||
        MultiTouch<=0 || (Touch!=static_cast<uint32>(MultiTouch) && !(bAllowInactive && NullTouch>0 && Touch==static_cast<uint32>(NullTouch))) ||
        !Min.Equals(TriggerBounds.Min,.01) || !Max.Equals(TriggerBounds.Max,.01)) return false;
    if (Touch==static_cast<uint32>(NullTouch))
    {
        uint32 Think=0; float Due=0; const int32 Remove=Server.GetProgram().FindFunction(TEXT("SUB_Remove"));
        if (Remove<=0 || !Word(Server,Trigger,TEXT("think"),Think,Error) || !Number(Server,Trigger,TEXT("nextthink"),Due,Error) ||
            Think!=static_cast<uint32>(Remove) || Due<=0.f || Due<Server.GetTime()-.001f || Due>Server.GetTime()+.101f ||
            (bObservedFired && Due!=RemoveTime)) return false;
    }
    // Every downstream brush can move after the touch, including one behind
    // a relay or delay. The whole approach and retreat must avoid its travel.
    for (const FBox& Sweep : Effects.MoverSweeps) if (Sweep.Intersect(TouchBounds)) return false;
    return Effects.Server==&Server && !Effects.Contracts.IsEmpty();
}

bool FQuakeBotTriggerAction::Safe(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FString& Error,bool bTouchOnly) const
{
    FBox Checked=bTouchOnly ? TouchBounds : WalkBounds;
    if (!bTouchOnly) { Checked+=TouchBounds.Min; Checked+=TouchBounds.Max; }
    TArray<FBox> Triggers; TArray<int32> Entities;
    if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error,&Entities)) return false;
    int32 Own=0;
    for (int32 I=0; I<Triggers.Num(); ++I)
    {
        const FBox& Box=Triggers[I];
        if (Entities[I]==Trigger && Box.Min.Equals(TriggerBounds.Min,.01) && Box.Max.Equals(TriggerBounds.Max,.01)) { ++Own; continue; }
        if (Checked.Intersect(Box)) return false;
    }
    bool Blocked=false; if (!Trace.HasSolidEntityInBox(Checked,Client,Blocked,Error)) return false;
    // The validated fired one-shot has SUB_Null and is deliberately absent
    // from unsafe bounds while it waits for removal. Other triggers remain.
    return Own==(bTouchOnly && bObservedFired ? 0 : 1) && !Blocked;
}

bool FQuakeBotTriggerAction::Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
    const FQuakeBotNavigation& Graph,const FQuakeBotNavigation::FWorldFit& Fit,int32 InClient,
    const FVector& Origin,const FVector& Goal,float Time,bool& Found,FString& Error,int32 RequiredSource)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotTriggerPlan);
    Reset(); Found=false; bSucceeded=false; Error.Reset();
    if (InClient<=0 || InClient>Server.GetMaxClients() || Origin.ContainsNaN() || Goal.ContainsNaN() || !FMath::IsFinite(Time)) return true;
    auto& Host=Server.GetHost();
    struct FCandidate { int32 Trigger,From,To,Edge; double Score; FBox Bounds; FString Target; FVector Start,End; };
    TArray<FCandidate> Candidates;
    for (int32 E=Server.GetMaxClients()+1; E<Host.GetEntityCount() && Candidates.Num()<256; ++E)
    {
        if (RequiredSource>0 && E!=RequiredSource) continue;
        if (!Host.IsAlive(E)) continue;
        FString Class,Name; if (!Text(Server,E,TEXT("classname"),Class,Error)) return false;
        if (Class!=TEXT("trigger_once") || !Text(Server,E,TEXT("target"),Name,Error) || Name.IsEmpty()) continue;
        FVector Min,Max; if (!Vector(Server,E,TEXT("absmin"),Min,Error) || !Vector(Server,E,TEXT("absmax"),Max,Error)) return false;
        const FBox Box(Min,Max); if (!Box.IsValid) continue;
        for (int32 From=0; From<Graph.GetNodes().Num() && Candidates.Num()<256; ++From)
        {
            const auto& Node=Graph.GetNodes()[From]; const FVector A=Node.Origin+FVector(0,0,24);
            if (!Fit.NodeClear.IsValidIndex(From) || !Fit.NodeClear[From] || FVector::DistSquared2D(Origin,A)>1024.0*1024.0) continue;
            if (RequiredSource>0 && Box.ComputeSquaredDistanceToPoint(A)<=256.0*256.0 &&
                !FBox(Box.Min-FVector(24,24,32),Box.Max+FVector(24,24,24)).IsInsideOrOn(A))
            {
                // An intentional touch needs a safe contact and return, not
                // a graph edge crossing the entire activation volume. The
                // same native prediction and live checks below prove both.
                FVector Contact=Box.GetClosestPointTo(A); Contact.Z=A.Z;
                if (FVector::DistSquared2D(A,Contact)>1.0)
                    Candidates.Add({E,From,INDEX_NONE,INDEX_NONE,FVector::DistSquared2D(Origin,A),Box,Name,A,Contact});
            }
            for (int32 Edge=Node.FirstLink; Edge<Node.FirstLink+Node.LinkCount && Candidates.Num()<256; ++Edge)
            {
                const int32 To=Graph.GetLinks()[Edge].Target; const FVector B=Graph.GetNodes()[To].Origin+FVector(0,0,24);
                const bool bGenerated=Fit.GeneratedWalk.IsValidIndex(Edge) && Fit.GeneratedWalk[Edge];
                const bool bOrdinary=!Fit.bGenerated && Graph.GetLinks()[Edge].Type==0 && Fit.WalkLinkClear.IsValidIndex(Edge) &&
                    (Fit.WalkLinkClear[Edge] || RequiredSource>0);
                FBox Bounds(ForceInit);
                if (bGenerated && Fit.SimulatedWalkBounds.IsValidIndex(Edge)) Bounds=Fit.SimulatedWalkBounds[Edge];
                else if (bOrdinary)
                { Bounds+=A+FVector(-24,-24,-32); Bounds+=A+FVector(24,24,50); Bounds+=B+FVector(-24,-24,-32); Bounds+=B+FVector(24,24,50); }
                if (Graph.GetLinks()[Edge].Type!=0 || !Fit.NodeClear.IsValidIndex(To) || !Fit.NodeClear[To] ||
                    (!bGenerated && !bOrdinary) || !Bounds.IsValid || !Bounds.Intersect(Box) ||
                    (RequiredSource==0 && FVector::DistSquared2D(B,Goal)>=FVector::DistSquared2D(A,Goal))) continue;
                const bool AcrossX=(A.X<Min.X-20 && B.X>Max.X+20) || (B.X<Min.X-20 && A.X>Max.X+20);
                const bool AcrossY=(A.Y<Min.Y-20 && B.Y>Max.Y+20) || (B.Y<Min.Y-20 && A.Y>Max.Y+20);
                if (AcrossX || AcrossY) Candidates.Add({E,From,To,Edge,FVector::DistSquared2D(Origin,A),Box,Name,A,B});
            }
        }
    }
    Candidates.Sort([](const FCandidate& A,const FCandidate& B) { return A.Score<B.Score; });
    for (int32 I=0; I<FMath::Min(16,Candidates.Num()); ++I)
    {
        const auto& C=Candidates[I]; Trigger=C.Trigger; Generation=Host.GetEntityGeneration(Trigger); Client=InClient;
        const auto Refused=[&](const TCHAR* Reason) {
            if (FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
                UE_LOG(LogTemp,Display,TEXT("Trigger action %d candidate %d -> %d refused %s"),C.Trigger,C.From,C.To,Reason);
        };
        TriggerBounds=C.Bounds; Target=C.Target;
        Start=C.Start; End=C.End;
        if (Fit.GeneratedWalk.IsValidIndex(C.Edge) && Fit.GeneratedWalk[C.Edge]) WalkBounds=Fit.SimulatedWalkBounds[C.Edge];
        else
        {
            bool Arrived=false,Liquid=false; FBox Bounds(ForceInit);
            if (!FQuakeBotWalkProbe::Simulate(Trace,Start,End,Arrived,Error,0,&Bounds,&Liquid,144)) return false;
            if (!Arrived || Liquid || !Bounds.IsValid) continue;
            WalkBounds=FBox(Bounds.Min-FVector(8,8,8),Bounds.Max+FVector(8,8,0));
        }
        // The action only needs to reach the trigger, then retreat. Screen the
        // player's approach to first contact against the target doors' travel.
        const FVector Min=TriggerBounds.Min-FVector(16,16,32),Max=TriggerBounds.Max+FVector(16,16,24),Delta=End-Start;
        double Enter=0.0,Exit=1.0;
        for (int32 Axis=0; Axis<3 && Enter<=Exit; ++Axis)
        {
            if (FMath::Abs(Delta[Axis])<1.e-6) { if (Start[Axis]<Min[Axis] || Start[Axis]>Max[Axis]) Enter=2.0; continue; }
            double A=(Min[Axis]-Start[Axis])/Delta[Axis],B=(Max[Axis]-Start[Axis])/Delta[Axis]; if (A>B) Swap(A,B);
            Enter=FMath::Max(Enter,A); Exit=FMath::Min(Exit,B);
        }
        if (Enter>Exit || Enter<0.0 || Enter>1.0) continue;
        FVector Contact=Start+Delta*FMath::Min(1.0,Enter+.04);
        // Interpolated height can float above a drop. Use its actual world
        // floor before proving that a native walk can regain the approach.
        FQuakeCTraceResult ContactFloor;
        if (!Trace.TraceWorldHull(Contact+FVector(0,0,2),Contact-FVector(0,0,18),FVector(-16,-16,-24),FVector(16,16,32),ContactFloor,Error)) return false;
        if (ContactFloor.bStartSolid || ContactFloor.bAllSolid || ContactFloor.Fraction>=1.f || ContactFloor.PlaneNormal.Z<.7)
        {
            Refused(TEXT("contact floor"));
            if (FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
                UE_LOG(LogTemp,Display,TEXT("Trigger contact %s from %s to %s floor %g solid %d/%d normal %g"),
                    *Contact.ToString(),*Start.ToString(),*End.ToString(),ContactFloor.Fraction,
                    ContactFloor.bStartSolid,ContactFloor.bAllSolid,ContactFloor.PlaneNormal.Z);
            continue;
        }
        Contact=ContactFloor.EndPosition;
        bool Returned=false,ReturnLiquid=false; FBox ReturnBounds(ForceInit);
        if (!FQuakeBotWalkProbe::Simulate(Trace,Contact,Start,Returned,Error,0,&ReturnBounds,&ReturnLiquid,144,nullptr,8.f,8.25f)) return false;
        if (!Returned || ReturnLiquid || !ReturnBounds.IsValid) { Refused(TEXT("native return")); continue; }
        TouchBounds=FBox(ForceInit); TouchBounds+=Start+FVector(-24,-24,-32); TouchBounds+=Start+FVector(24,24,32);
        TouchBounds+=Contact+FVector(-24,-24,-32); TouchBounds+=Contact+FVector(24,24,32);
        TouchBounds+=ReturnBounds.Min-FVector(8,8,8); TouchBounds+=ReturnBounds.Max+FVector(8,8,0);
        // Native walking can step above the straight contact segment. Keep
        // its predicted vertical envelope while shortening only the approach.
        TouchBounds.Min.Z=FMath::Min(TouchBounds.Min.Z,WalkBounds.Min.Z);
        TouchBounds.Max.Z=FMath::Max(TouchBounds.Max.Z,WalkBounds.Max.Z);
        bool Supported=false;
        if (!FQuakeBotActionEffects::Capture(Server,Trigger,0,Client,Effects,Supported,Error)) return false;
        if (!Supported) { Refused(TEXT("effects")); continue; }
        if (!Valid(Server,Error)) { Refused(TEXT("source or mover sweep")); if (!Error.IsEmpty()) return false; continue; }
        if (!Safe(Server,Trace,Error)) { Refused(TEXT("live bounds")); if (!Error.IsEmpty()) return false; continue; }
        FString Ignored; if (!Navigator.SetGoal(Origin,C.From,Trace,Ignored)) { Refused(TEXT("start route")); continue; }
        if (FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics")))
            UE_LOG(LogTemp,Display,TEXT("Trigger action %d planned from client %s start %s end %s contact %s walk %s/%s touch %s/%s"),
                Trigger,*Origin.ToString(),*Start.ToString(),*End.ToString(),*Contact.ToString(),
                *WalkBounds.Min.ToString(),*WalkBounds.Max.ToString(),*TouchBounds.Min.ToString(),*TouchBounds.Max.ToString());
        StartTime=Time; FiredTime=RemoveTime=0.f; bApproached=false; Found=true; return true;
    }
    Reset(); return true;
}

bool FQuakeBotTriggerAction::Advance(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,FQuakeBotNavigator& Navigator,
    const FVector& Origin,float Time,FQuakeCPlayerCommand& Command,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotTriggerAdvance);
    Error.Reset(); if (!IsActive()) return true;
    Command.ForwardMove=Command.SideMove=Command.UpMove=0.f; Command.bJump=false;
    auto& Host=Server.GetHost(); const bool bAlive=Host.IsAlive(Trigger);
    const bool Diagnostics=FParse::Param(FCommandLine::Get(),TEXT("QuakeBotActionEffectsDiagnostics"));
    auto Cancel=[&](const TCHAR* Reason) {
        if (Diagnostics)
        {
            FString Ignored; FVector Velocity=FVector::ZeroVector; uint32 Touch=0;
            Vector(Server,Client,TEXT("velocity"),Velocity,Ignored);
            if (bAlive) Word(Server,Trigger,TEXT("touch"),Touch,Ignored);
            UE_LOG(LogTemp,Display,TEXT("Trigger action %d cancelled %s at %s velocity %s start %s alive %d approached %d fired %d callback %s age %.3f firedAge %.3f error %s"),
                Trigger,Reason,*Origin.ToString(),*Velocity.ToString(),*Start.ToString(),bAlive,bApproached,bObservedFired,
                *Server.GetProgram().GetFunctionName(static_cast<int32>(Touch)),Time-StartTime,Time-FiredTime,*Error);
        }
        bSucceeded=false; Reset(); return Error.IsEmpty();
    };
    if (Origin.ContainsNaN() || !FMath::IsFinite(Time) || Time<StartTime || Host.GetEntityGeneration(Trigger)!=Generation) return Cancel(TEXT("identity or time"));
    if (bAlive)
    {
        if (!Valid(Server,Error,bApproached)) return Cancel(TEXT("source contract"));
        uint32 Touch=0; if (!Word(Server,Trigger,TEXT("touch"),Touch,Error)) return false;
        const int32 NullTouch=Server.GetProgram().FindFunction(TEXT("SUB_Null"));
        const bool bFired=bApproached && NullTouch>0 && Touch==static_cast<uint32>(NullTouch);
        if (bObservedFired && !bFired) return Cancel(TEXT("source reactivated"));
        if (bFired && !bObservedFired)
        {
            if (!Number(Server,Trigger,TEXT("nextthink"),RemoveTime,Error)) return false;
            bObservedFired=true; FiredTime=Time;
            if (Diagnostics) UE_LOG(LogTemp,Display,TEXT("Trigger action %d observed fire at %s age %.3f removal %.3f"),
                Trigger,*Origin.ToString(),Time-StartTime,RemoveTime);
        }
    }
    // Removal is expected only after an observed one-shot fire scheduled its
    // own SUB_Remove. Disappearance or edict reuse is not evidence of success.
    else if (!bObservedFired || Time+.001f<RemoveTime) return Cancel(TEXT("unobserved or early removal"));
    if ((!bObservedFired && Time-StartTime>15.f) ||
        (bObservedFired && Time-FiredTime>Effects.DelayBudget+15.f)) return Cancel(TEXT("deadline"));
    if (bApproached)
    {
        const FBox& Checked=bObservedFired ? TouchBounds : WalkBounds;
        if (!Checked.IsInsideOrOn(Origin+FVector(-16,-16,-24)) ||
            !Checked.IsInsideOrOn(Origin+FVector(16,16,32))) return Cancel(TEXT("player outside checked hull bounds"));
    }
    FQuakeBotActionEffects::FObservation Observation;
    if (!FQuakeBotActionEffects::Observe(Server,Effects,bObservedFired,Observation,Error)) return false;
    if (Observation.Status==FQuakeBotActionEffects::EStatus::Invalid) return Cancel(TEXT("effect contract"));
    if (!Safe(Server,Trace,Error,bObservedFired)) return Cancel(TEXT("live obstacle bounds"));
    if (bObservedFired)
    {
        FVector Velocity;
        if (!Vector(Server,Client,TEXT("velocity"),Velocity,Error)) return false;
        const FVector Back(Start.X-Origin.X,Start.Y-Origin.Y,0),Motion(Velocity.X,Velocity.Y,0);
        if (Back.SizeSquared()>8.0*8.0 || Motion.SizeSquared()>8.0*8.0)
        {
            // The effect may take seconds after the source disappears. Brake
            // actual velocity before holding the approach; zero input alone
            // lets the old full-speed retreat drift outside its safe bounds.
            const double Limit=FVector::DotProduct(Back,Motion)<0.0 ? 320.0 : 120.0;
            const FVector Wish=(Back*8.0-Motion*.75).GetClampedToMaxSize(Limit);
            if (!Wish.IsNearlyZero())
            {
                Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Wish.Y,Wish.X)),0);
                Command.ForwardMove=float(Wish.Size());
            }
        }
        else if (!bAlive && Observation.bSourceConsumed && !Observation.bPendingDelay &&
            (Observation.Status==FQuakeBotActionEffects::EStatus::Complete || Observation.Status==FQuakeBotActionEffects::EStatus::Progress))
        {
            float Flags=0,Water=0;
            if (!Number(Server,Client,TEXT("flags"),Flags,Error) || !Number(Server,Client,TEXT("waterlevel"),Water,Error)) return false;
            if (Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) || !(int32(Flags)&512) ||
                Water!=0.f || FMath::Abs(Origin.Z-Start.Z)>8.25 || FMath::Abs(Velocity.Z)>8.f) return true;
            // A verified counter decrement can complete this input while a
            // later plan supplies the remaining inputs. A queued delay cannot.
            if (Diagnostics) UE_LOG(LogTemp,Display,TEXT("Trigger action %d completed at %s age %.3f"),Trigger,*Origin.ToString(),Time-StartTime);
            bSucceeded=true; Reset();
        }
        return true;
    }
    if (!bApproached)
    {
        bool Arrived=false; if (!Navigator.Advance(Origin,Command,Arrived,Error)) return false;
        if (Navigator.IsRouteBlocked()) return Cancel(TEXT("approach route blocked"));
        if (!Arrived) return true;
        bool Ready=false,SafeEntry=false;
        if (!PrepareEntry(Server,Trace,Client,Origin,Start,Effects,Command,Ready,SafeEntry,Error)) return false;
        if (!SafeEntry) return Cancel(TEXT("precise entry prediction"));
        if (!Ready) return true;
        bApproached=true;
        if (Diagnostics) UE_LOG(LogTemp,Display,TEXT("Trigger action %d approach arrived at %s start %s age %.3f"),
            Trigger,*Origin.ToString(),*Start.ToString(),Time-StartTime);
    }
    const FVector Delta=End-Origin;
    Command.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Delta.Y,Delta.X)),0);
    Command.ForwardMove=220.f; Command.SideMove=Command.UpMove=0.f; return true;
}
