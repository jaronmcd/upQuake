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
#include "QuakeBotSenses.h"
#include "QuakeBotSkill.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCvars.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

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
    struct FThreat { FVector Point=FVector::ZeroVector,Velocity=FVector::ZeroVector; double Time=.8,Distance=0; bool bGrenade=false; };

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
        double BestDistance=TNumericLimits<double>::Max(),BestTime=0;
        FVector BestPoint=Position,Previous=Position;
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
            if (Distance<BestDistance) { BestDistance=Distance; BestPoint=Closest; BestTime=(Time-Step)+Step*Hit.Fraction*Along; }
            Previous=Hit.EndPosition;
            if (Hit.Fraction<1.f) break;
        }
        if (BestDistance>144.0*144.0 || (!bGrenade && BestTime<=0)) return true;
        Out.Point=BestPoint; Out.Velocity=Velocity; Out.Distance=FMath::Sqrt(BestDistance);
        Out.Time=FMath::Clamp(BestTime,.08,Horizon); Out.bGrenade=bGrenade; bThreat=true; return true;
    }
}

bool FQuakeBotDodge::Update(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
    const FVector& ViewOffset,const FVector& ViewAngles,float Time,float Skill,FVector& OutWorldMove,bool& bDodge,FString& Error)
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
    FThreat Threat; bool bThreat=false;
    if (Time>=NextScan)
    {
        NextScan=Time+.075f;
        TArray<FObservation> Observed;
        double Best=TNumericLimits<double>::Max(); int32 Selected=INDEX_NONE; uint64 SelectedGeneration=0; float SelectedFirst=Time;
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
            const float Since=Previous ? Previous->FirstSeen : Time;
            // Keep observation memory bounded even under artificial projectile spam.
            if (Observed.Num()<32) Observed.Add({Other,OtherGeneration,Since,Time});
            const double Urgency=Candidate.Time+Candidate.Distance/500.0;
            if (Urgency<Best)
            { Best=Urgency; Selected=Other; SelectedGeneration=OtherGeneration; SelectedFirst=Since; Threat=Candidate; }
        }
        Seen=MoveTemp(Observed); Projectile=Selected; ProjectileGeneration=SelectedGeneration; FirstSeen=SelectedFirst;
        bThreat=Selected!=INDEX_NONE;
    }
    else if (Projectile!=INDEX_NONE && Host.IsAlive(Projectile) && Host.GetEntityGeneration(Projectile)==ProjectileGeneration)
    {
        if (!Inspect(Server,Trace,Entity,Projectile,Origin,Origin+ViewOffset,ViewAngles,Profile.FieldOfView,Threat,bThreat,Error)) return false;
    }
    if (!bThreat)
    {
        Seen.RemoveAll([&](const FObservation& O) { return O.Entity==Projectile; });
        Projectile=INDEX_NONE; LastDirection=FVector::ZeroVector; return true;
    }
    if (Time-FirstSeen+1.e-5f<Profile.Reaction) return true;
    FVector Velocity; if (!Vector(Server,Entity,TEXT("velocity"),Velocity,Error)) return false;
    const FVector Along=Threat.Velocity.GetSafeNormal2D();
    const FVector Side=Along.IsNearlyZero() ? FVector(1,0,0) : FVector(Along.Y,-Along.X,0);
    FVector Away=(Origin-Threat.Point).GetSafeNormal2D();
    if (Away.IsNearlyZero()) Away=Along;
    const FVector Choices[]={Side,-Side,Away,(Away+Side).GetSafeNormal2D(),(Away-Side).GetSafeNormal2D()};
    const double Travel=FMath::Clamp(320.0*Threat.Time,24.0,96.0),Initial=FVector::DistSquared(Origin,Threat.Point);
    double BestScore=Initial+16.0*16.0; FVector BestDirection=FVector::ZeroVector;
    // Running along a rocket's line merely delays the impact. Rockets always
    // use lateral escape; a grenade's nearby blast also permits moving away.
    const int32 ChoiceCount=Threat.bGrenade ? UE_ARRAY_COUNT(Choices) : 2;
    FQuakeBotCombatMovement::FProbeBatch Batch;
    for (int32 I=0; I<ChoiceCount; ++I)
    {
        const FVector& Direction=Choices[I];
        if (Direction.IsNearlyZero()) continue;
        const double Clearance=FVector::DistSquared(Origin+Direction*Travel,Threat.Point);
        if (Clearance<=Initial+16.0*16.0) continue;
        bool bSafe=false;
        if (!FQuakeBotCombatMovement::CanWalk(Server,Trace,Entity,Origin,Direction,96.f,bSafe,Error,&Batch)) return false;
        if (!bSafe) continue;
        const double Score=Clearance+FVector::DotProduct(Direction,LastDirection)*256.0+FVector::DotProduct(Direction,Velocity)*2.0;
        if (Score>BestScore) { BestScore=Score; BestDirection=Direction; }
    }
    if (!BestDirection.IsNearlyZero())
    { LastDirection=BestDirection; OutWorldMove=BestDirection*320.0; bDodge=bDodging=true; }
    return true;
}
