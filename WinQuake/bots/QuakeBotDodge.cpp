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
#include "QuakeBotDodge.h"
#include "QuakeBotCombatMovement.h"
#include "QuakeBotEvasion.h"
#include "QuakeBotSenses.h"
#include "QuakeBotSkill.h"
#include "QuakeBotTrial.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCvars.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "../sv_bots.h"

namespace
{
    bool Read(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float* Out,int32 Count,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]={};
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,Count,Words,Error))
        { if (Error.IsEmpty()) Error=FString::Printf(TEXT("Projectile avoidance needs field %s"),Name); return false; }
        FMemory::Memcpy(Out,Words,Count*sizeof(float));
        for (int32 I=0; I<Count; ++I) if (!FMath::IsFinite(Out[I])) { Error=TEXT("Invalid projectile avoidance state"); return false; }
        return true;
    }
    bool Vector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    { float V[3]; if (!Read(Server,Entity,Name,V,3,Error)) return false; Out=FVector(V[0],V[1],V[2]); return true; }
    struct FThreat { FQuakeBotEvasion::FMissile Missile; double Time=.8,Distance=0; };

    // Forecast only from a presently visible projectile's position and velocity.
    // Grenades stop at their first predicted bounce: subsequent unseen bounces
    // and exact fuse deadlines are deliberately not knowledge the bot receives.
    bool Inspect(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,int32 Projectile,
        const FVector& Origin,const FVector& Eye,const FVector& ViewAngles,float Fov,FThreat& Out,bool& bThreat,FString& Error)
    {
        bThreat=false;
        auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
        if (!Host.IsAlive(Projectile)) return true;
        FQuakeCDefinition ClassField,OwnerField; uint32 Class=0,Owner=0;
        if (!Program.FindField(TEXT("classname"),ClassField) || !Program.FindField(TEXT("owner"),OwnerField) ||
            !Host.ReadEntityField(Projectile,ClassField.Offset,1,&Class,Error) || !Host.ReadEntityField(Projectile,OwnerField.Offset,1,&Owner,Error)) return false;
        if (Class>MAX_int32 || Owner==uint32(Client)) return true;
        const FString Name=Server.GetRuntime().GetString(int32(Class));
        const bool bGrenade=Name==TEXT("grenade");
        if (Name!=TEXT("missile") && !bGrenade) return true;
        float Solid,Move,Model; FVector Position,Velocity;
        if (!Read(Server,Projectile,TEXT("solid"),&Solid,1,Error) || !Read(Server,Projectile,TEXT("movetype"),&Move,1,Error) ||
            !Read(Server,Projectile,TEXT("modelindex"),&Model,1,Error) ||
            !Vector(Server,Projectile,TEXT("origin"),Position,Error) || !Vector(Server,Projectile,TEXT("velocity"),Velocity,Error)) return false;
        if (Solid!=2.f || Model<=0.f || Move!=(bGrenade ? 10.f : 9.f) || Position.GetAbsMax()>1000000 || Velocity.SizeSquared()>4000.0*4000.0 ||
            FVector::DistSquared(Origin,Position)>1024.0*1024.0 || !FQuakeBotSenses::InViewCone(ViewAngles,Position-Eye,Fov)) return true;
        FQuakeCTraceResult Sight;
        if (!Trace.TraceLine(Eye,Position,0,Client,Sight,Error)) return false;
        if (Sight.bStartSolid || Sight.bAllSolid || (Sight.Fraction<1.f && Sight.HitEntity!=Projectile)) return true;
        const FVector Toward=Origin-Position;
        const double Closing=FVector::DotProduct(Toward,Velocity);
        if ((!bGrenade && (Closing<=0 || Velocity.SizeSquared()<100.0*100.0)) ||
            (bGrenade && Closing<=0 && Velocity.SizeSquared()>80.0*80.0 && Toward.SizeSquared()>96.0*96.0)) return true;
        const double Gravity=bGrenade ? FQuakeCvars::Get().GetFloat(TEXT("sv_gravity")) : 0.0;
        if (!FMath::IsFinite(Gravity) || Gravity<0 || Gravity>4000) return true;
        botmissile_t Kind{};
        if (!BotSV_Missile(Projectile,&Kind)) return true;
        double BestDistance=TNumericLimits<double>::Max(),BestTime=0;
        double Stops=FQuakeBotEvasion::Horizon*2.0; FVector Previous=Position;
        constexpr double Horizon=.8;
        // Rockets have an exact straight forecast and need only one sweep.
        // Grenade chords are at most one unit off an 800-unit gravity arc.
        const int32 Steps=bGrenade ? 8 : 1; const double Step=Horizon/Steps;
        for (int32 I=1; I<=Steps; ++I)
        {
            const double Time=Step*I;
            const FVector Next=Position+Velocity*Time-FVector(0,0,.5*Gravity*Time*Time);
            FQuakeCTraceResult Hit;
            if (!Trace.TraceEntityHull(Previous,Next,FVector::ZeroVector,FVector::ZeroVector,1,Projectile,Hit,Error)) return false;
            if (Hit.bStartSolid || Hit.bAllSolid) return true;
            const FVector Segment=Hit.EndPosition-Previous;
            const double Along=Segment.SizeSquared()>0 ? FMath::Clamp(FVector::DotProduct(Origin-Previous,Segment)/Segment.SizeSquared(),0.0,1.0) : 0;
            const FVector Closest=Previous+Segment*Along;
            const double Distance=FVector::DistSquared(Origin,Closest);
            if (Distance<BestDistance) { BestDistance=Distance; BestTime=(Time-Step)+Step*Hit.Fraction*Along; }
            Previous=Hit.EndPosition;
            if (Hit.Fraction<1.f) { Stops=Time-Step+Step*Hit.Fraction; break; }
        }
        // Far enough past that no step could take the bot into its blast
        if (BestDistance>224.0*224.0 || (!bGrenade && BestTime<=0)) return true;
        Out.Missile={Position,Velocity,Gravity,Stops,Kind.damage,Kind.splash,Kind.radius,bGrenade};
        Out.Distance=FMath::Sqrt(BestDistance); Out.Time=FMath::Clamp(BestTime,.08,Horizon); bThreat=true; return true;
    }
}

bool FQuakeBotDodge::Update(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
    const FVector& ViewOffset,const FVector& ViewAngles,const FVector& Wish,float Time,float Skill,FVector& OutWorldMove,bool& bDodge,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotDodgeMove);
    Error.Reset(); OutWorldMove=FVector::ZeroVector; bDodge=bDodging=false;
    if (!Trace.IsOwnedBy(Server) || !FMath::IsFinite(Time) || !FMath::IsFinite(Skill) || Origin.ContainsNaN() || ViewOffset.ContainsNaN() || ViewAngles.ContainsNaN())
    { Error=TEXT("Invalid projectile avoidance observation"); return false; }
    auto& Host=Server.GetHost();
    if (Entity<1 || Entity>Server.GetMaxClients() || !Host.IsAlive(Entity)) { Reset(); return true; }
    const uint64 CurrentGeneration=Host.GetEntityGeneration(Entity);
    if (Owner!=&Server || World!=&Trace || Client!=Entity || Generation!=CurrentGeneration || Revision!=Trace.GetWorldRevision() || Time<LastTime)
    {
        Reset(); Owner=&Server; World=&Trace; Client=Entity; Generation=CurrentGeneration; Revision=Trace.GetWorldRevision();
    }
    LastTime=Time;
    float Health,Dead,Water,Flags,Move,TeleportUntil,FixAngle;
    if (!Read(Server,Entity,TEXT("health"),&Health,1,Error) || !Read(Server,Entity,TEXT("deadflag"),&Dead,1,Error) ||
        !Read(Server,Entity,TEXT("waterlevel"),&Water,1,Error) || !Read(Server,Entity,TEXT("flags"),&Flags,1,Error) ||
        !Read(Server,Entity,TEXT("movetype"),&Move,1,Error) || !Read(Server,Entity,TEXT("teleport_time"),&TeleportUntil,1,Error) ||
        !Read(Server,Entity,TEXT("fixangle"),&FixAngle,1,Error)) return false;
    if (Flags<0 || Flags>=16777216 || Flags!=FMath::FloorToFloat(Flags)) { Error=TEXT("Invalid avoidance player flags"); return false; }
    if (Health<=0 || Dead!=0 || Water!=0 || Move!=3 || !(int32(Flags)&512) || (int32(Flags)&2048) ||
        TeleportUntil>Time || FixAngle!=0.f) { Reset(); return true; }
    const FQuakeBotSkill Profile=FQuakeBotSkill::FromValue(Skill);
    if (Time>=NextScan)
    {
        NextScan=Time+.075f;
        TArray<FObservation> Observed;
        FQuakeCDefinition ClassField; if (!Server.GetProgram().FindField(TEXT("classname"),ClassField)) return false;
        for (int32 Other=Server.GetMaxClients()+1; Other<Host.GetEntityCount(); ++Other)
        {
            if (!Host.IsAlive(Other)) continue;
            uint32 Class=0; if (!Host.ReadEntityField(Other,ClassField.Offset,1,&Class,Error)) return false;
            if (Class>MAX_int32) continue;
            const FString Name=Server.GetRuntime().GetString(int32(Class));
            if (Name!=TEXT("missile") && Name!=TEXT("grenade")) continue;
            FThreat Candidate; bool bIncoming=false;
            if (!Inspect(Server,Trace,Entity,Other,Origin,Origin+ViewOffset,ViewAngles,Profile.FieldOfView,Candidate,bIncoming,Error)) return false;
            if (!bIncoming) continue;
            const uint64 OtherGeneration=Host.GetEntityGeneration(Other);
            const auto* Previous=Seen.FindByPredicate([&](const FObservation& O) { return O.Entity==Other && O.Generation==OtherGeneration && Time-O.LastSeen<=.2f; });
            // Keep observation memory bounded even under artificial projectile spam.
            if (Observed.Num()<32) Observed.Add({Other,OtherGeneration,Previous ? Previous->FirstSeen : Time,Time,Candidate.Time+Candidate.Distance/500.0});
        }
        Observed.Sort([](const FObservation& A,const FObservation& B) { return A.Urgency<B.Urgency; });
        Seen=MoveTemp(Observed);
    }
    // All it's had time to take in, the soonest first, where they are now.
    // More than these at once is more than anyone keeps track of.
    TArray<FQuakeBotEvasion::FMissile> Missiles; Projectile=INDEX_NONE;
    for (FObservation& One : Seen)
    {
        if (Missiles.Num()>=(FQuakeBotTrial::FightsByEstimate(Entity) ? MostAtOnce(Skill) : 1)) break;
        if (Time-One.FirstSeen+1.e-5f<Profile.Reaction || !Host.IsAlive(One.Entity) || Host.GetEntityGeneration(One.Entity)!=One.Generation) continue;
        FThreat Threat; bool bThreat=false;
        if (!Inspect(Server,Trace,Entity,One.Entity,Origin,Origin+ViewOffset,ViewAngles,Profile.FieldOfView,Threat,bThreat,Error)) return false;
        if (!bThreat) continue;
        if (Projectile==INDEX_NONE) Projectile=One.Entity;
        One.LastSeen=Time; Missiles.Add(Threat.Missile);
    }
    if (Missiles.IsEmpty()) { LastDirection=FVector::ZeroVector; return true; }
    FVector Velocity; if (!Vector(Server,Entity,TEXT("velocity"),Velocity,Error)) return false;
    FQuakeBotCombatMovement::FProbeBatch Batch; bool bFailed=false;
    const FVector Way=FQuakeBotEvasion::Choose(Origin,Velocity,Wish,LastDirection,320.0,Missiles,[&](const FVector& Direction) {
        bool bSafe=false;
        if (bFailed || !FQuakeBotCombatMovement::CanWalk(Server,Trace,Entity,Origin,Direction,96.f,bSafe,Error,&Batch)) { bFailed=true; return false; }
        return bSafe;
    });
    if (bFailed) return false;
    LastDirection=Way;
    if (!Way.IsNearlyZero())
    {
        OutWorldMove=Way*320.0; bDodge=bDodging=true;
    }
    return true;
}
