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
#include "QuakeBotSwimBrake.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    bool Read(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float* Values,int32 Count,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]={};
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,Count,Words,Error))
        { if (Error.IsEmpty()) Error=FString::Printf(TEXT("Swim braking needs %s"),Name); return false; }
        FMemory::Memcpy(Values,Words,Count*sizeof(float));
        for (int32 I=0; I<Count; ++I) if (!FMath::IsFinite(Values[I])) { Error=TEXT("Invalid swim braking state"); return false; }
        return true;
    }
    FQuakeCPlayerCommand BrakingCommand(const FVector& Velocity,double Yaw)
    {
        FQuakeCPlayerCommand Out; Out.ViewAngles=FVector(0,Yaw,0);
        FVector Wish=(-Velocity*.75).GetClampedToMaxSize(160.0);
        // A zero command activates Quake's automatic downward sink. Small
        // nonzero buoyancy keeps a settled swimmer ready for the next plan.
        if (Wish.SizeSquared()<1.0) Wish=FVector(0,0,1);
        const double Angle=FMath::DegreesToRadians(Yaw),C=FMath::Cos(Angle),S=FMath::Sin(Angle);
        Out.ForwardMove=static_cast<float>(Wish.X*C+Wish.Y*S);
        Out.SideMove=static_cast<float>(Wish.X*S-Wish.Y*C); Out.UpMove=static_cast<float>(Wish.Z);
        return Out;
    }
}

bool FQuakeBotSwimBrake::Steer(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& ViewAngles,FQuakeCPlayerCommand& Command,bool& bControls,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotSwimSteer);
    bControls=false; Error.Reset();
    if (!Trace.IsOwnedBy(Server) || Entity<=0 || !Server.GetHost().IsAlive(Entity) || Origin.ContainsNaN() || ViewAngles.ContainsNaN())
    { Error=TEXT("Invalid swim braking client or world"); return false; }
    float V[3],Punch[3],Health,Dead,Move,Water,Flags,Teleport,Fix;
    if (!Read(Server,Entity,TEXT("velocity"),V,3,Error) || !Read(Server,Entity,TEXT("health"),&Health,1,Error) ||
        !Read(Server,Entity,TEXT("deadflag"),&Dead,1,Error) || !Read(Server,Entity,TEXT("movetype"),&Move,1,Error) ||
        !Read(Server,Entity,TEXT("waterlevel"),&Water,1,Error) || !Read(Server,Entity,TEXT("flags"),&Flags,1,Error) ||
        !Read(Server,Entity,TEXT("teleport_time"),&Teleport,1,Error) || !Read(Server,Entity,TEXT("fixangle"),&Fix,1,Error) ||
        !Read(Server,Entity,TEXT("punchangle"),Punch,3,Error)) return false;
    if (Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) || Water<0 || Water>3)
    { Error=TEXT("Invalid swim braking movement flags"); return false; }
    const FVector InitialVelocity(V[0],V[1],V[2]);
    if (Health<=0 || Dead!=0 || Move!=3 || Water<2 || (static_cast<int32>(Flags)&2048) ||
        Teleport>Server.GetTime() || Fix!=0 || !FVector(Punch[0],Punch[1],Punch[2]).IsNearlyZero(.001) ||
        InitialVelocity.SizeSquared()>400.0*400.0) return true;
    float FrameTime=1.f/72.f; const int32 FrameOffset=Server.GetProgram().FindGlobal(TEXT("frametime"));
    if (FrameOffset!=INDEX_NONE && !Server.GetRuntime().GetFloat(FrameOffset,FrameTime))
    { Error=TEXT("Cannot read swim braking frame time"); return false; }
    if (!FMath::IsFinite(FrameTime) || FrameTime<0 || FrameTime>.1f) return true;
    const auto& Cvars=FQuakeCvars::Get(); FQuakeCUserMoveConfig Config;
    Config.FrameTime=FMath::Max(1.f/72.f,FrameTime); Config.MaxSpeed=Cvars.GetFloat(TEXT("sv_maxspeed"));
    Config.Friction=Cvars.GetFloat(TEXT("sv_friction")); Config.Accelerate=Cvars.GetFloat(TEXT("sv_accelerate"));
    if (!FMath::IsFinite(Config.MaxSpeed) || !FMath::IsFinite(Config.Friction) || !FMath::IsFinite(Config.Accelerate) ||
        Config.MaxSpeed<0 || Config.Friction<0 || Config.Accelerate<0)
    { Error=TEXT("Invalid swim braking movement settings"); return false; }
    if (Config.MaxSpeed>900 || Config.Friction>100 || Config.Accelerate>100) return true;
    const FVector Mins(-16,-16,-24),Maxs(16,16,32);
    FBox Bounds(ForceInit); FVector Position=Origin,Velocity=InitialVelocity;
    Bounds+=Position+Mins; Bounds+=Position+Maxs;
    const FQuakeCPlayerCommand Candidate=BrakingCommand(Velocity,ViewAngles.Y);
    const int32 Steps=FMath::Clamp(FMath::CeilToInt(.25f/Config.FrameTime),1,18);
    for (int32 Step=0; Step<=Steps; ++Step)
    {
        int32 Feet=0,Middle=0,Head=0;
        if (!Trace.PointContents(Position-FVector(0,0,23),Feet,Error) || !Trace.PointContents(Position+FVector(0,0,4),Middle,Error) ||
            !Trace.PointContents(Position+FVector(0,0,22),Head,Error)) return false;
        if (Feet!=-3 || Middle!=-3 || (Head!=-1 && Head!=-3)) return true;
        const FQuakeCPlayerCommand InputCommand=BrakingCommand(Velocity,ViewAngles.Y);
        if (Head==-1)
        {
            // Stock QC may launch a waist-deep swimmer before its hull meets
            // a lip. This action only models settling, so decline that launch.
            const double Angle=FMath::DegreesToRadians(ViewAngles.Y);
            const FVector Forward(FMath::Cos(Angle),FMath::Sin(Angle),0),Waist=Position+FVector(0,0,8),Eye=Position+FVector(0,0,32);
            FQuakeCTraceResult Low,High;
            if (!Trace.TraceEntityHull(Waist,Waist+Forward*24,FVector::ZeroVector,FVector::ZeroVector,1,Entity,Low,Error)) return false;
            if (Low.Fraction<1.f)
            {
                if (!Trace.TraceEntityHull(Eye,Eye+Forward*24,FVector::ZeroVector,FVector::ZeroVector,1,Entity,High,Error)) return false;
                if (High.Fraction==1.f && !High.bStartSolid && !High.bAllSolid) return true;
            }
        }
        if (Step==Steps) break;
        FQuakeCUserMoveInput Input; Input.Velocity=Velocity; Input.WaterLevel=2;
        Input.ViewAngles=Input.BodyAngles=InputCommand.ViewAngles; Input.ForwardMove=InputCommand.ForwardMove;
        Input.SideMove=InputCommand.SideMove; Input.UpMove=InputCommand.UpMove;
        if (!FQuakeCUserMove::Accelerate(Input,Config,Velocity,Error)) return false;
        FQuakeCTraceResult Hit;
        if (!Trace.TraceEntityHull(Position,Position+Velocity*Config.FrameTime,Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid) return true;
        if (Hit.Fraction<1.f)
        {
            // A static supporting floor can stop downward drift. Refuse walls
            // and moving entities, whose slides/touches are not modeled here.
            if (Hit.HitEntity!=0 || Hit.PlaneNormal.Z<.7 || Velocity.Z>0) return true;
            Velocity-=Hit.PlaneNormal*FMath::Min(0.0,FVector::DotProduct(Velocity,Hit.PlaneNormal));
        }
        Position=Hit.EndPosition; Bounds+=Position+Mins; Bounds+=Position+Maxs;
    }
    TArray<FBox> Triggers;
    if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error)) return false;
    for (const FBox& Trigger : Triggers) if (Bounds.ExpandBy(8).Intersect(Trigger)) return true;
    Command=Candidate; bControls=true; return true;
}
