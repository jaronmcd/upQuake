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
#include "QuakeBotRocketJump.h"
#include "QuakeBotArms.h"
#include "QuakeBotGeneratedNav.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCPlayerWalk.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    constexpr int32 OnGround=512,JumpReleased=4096;
    const FVector Mins(-16,-16,-24),Maxs(16,16,32);
    // Each game's launcher and what its blast does to whoever fired it.
    struct FLauncher
    {
        double Speed,Nudge;					// Nudge: seconds it's along already when it's fired
        double Ahead,Side,Raised;			// where it leaves, from the origin
        double Highest,Furthest;			// worth planning for
        float Hurts;						// the most it costs, before armor
    };
    FLauncher Launcher()
    {
        const int32 Game=FQuakeCUserMove::GetGame();
        if (Game==2) return {650.0,0.0,8.0,8.0,14.0,220.0,256.0,60.f};
        if (Game==3) return {900.0,.05,14.0,0.0,26.0,280.0,320.0,50.f};
        return {1000.0,0.0,8.0,0.0,16.0,200.0,192.0,60.f};
    }
    // The speed the blast adds. Quake's and Quake II's RadiusDamage come to the
    // same but for a fraction; Quake III's goes by the player's box and throws them up more.
    FVector Push(const FVector& Blast,const FVector& Origin)
    {
        if (FQuakeCUserMove::GetGame()==3)
        {
            const FVector Lower=Origin+Mins-FVector(1),Upper=Origin+Maxs+FVector(1);
            const FVector Nearest=Blast.ComponentMax(Lower).ComponentMin(Upper);
            const double Points=FMath::FloorToDouble(100.0*(1.0-FVector::Dist(Blast,Nearest)/120.0));
            return Points>0.0 ? (Origin-Blast+FVector(0,0,24)).GetSafeNormal()*(Points*5.0) : FVector::ZeroVector;
        }
        double Points=(120.0-.5*FVector::Dist(Blast,Origin+FVector(0,0,4)))*.5;
        if (FQuakeCUserMove::GetGame()==2) Points=FMath::FloorToDouble(Points);	// it pushes by whole points
        return (Origin-Blast).GetSafeNormal()*(FMath::Max(0.0,Points)*8.0);
    }
    bool Read(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,float* Out,int32 Count,FString& Error)
    {
        FQuakeCDefinition Field; uint32 Words[3]={};
        if (!Server.GetProgram().FindField(Name,Field) || !Server.GetHost().ReadEntityField(Entity,Field.Offset,Count,Words,Error))
        { if (Error.IsEmpty()) Error=FString::Printf(TEXT("Rocket jump needs player field %s"),Name); return false; }
        FMemory::Memcpy(Out,Words,Count*sizeof(float));
        for (int32 I=0; I<Count; ++I) if (!FMath::IsFinite(Out[I])) { Error=TEXT("Non-finite rocket jump player state"); return false; }
        return true;
    }
    bool Vector(FQuakeCServer& Server,int32 Entity,const TCHAR* Name,FVector& Out,FString& Error)
    { float V[3]; if (!Read(Server,Entity,Name,V,3,Error)) return false; Out=FVector(V[0],V[1],V[2]); return true; }
    bool Ready(FQuakeCServer& Server,int32 Entity,float Time,bool& bSafe,FString& Error)
    {
        bSafe=false;
        float Health,Armor,ArmorType,Items,Ammo,Water,Quad,Move,Dead,Teleport,Pause,Fix; FVector Punch;
        if (!Read(Server,Entity,TEXT("health"),&Health,1,Error) || !Read(Server,Entity,TEXT("armorvalue"),&Armor,1,Error) ||
            !Read(Server,Entity,TEXT("armortype"),&ArmorType,1,Error) || !Read(Server,Entity,TEXT("items"),&Items,1,Error) ||
            !Read(Server,Entity,TEXT("ammo_rockets"),&Ammo,1,Error) || !Read(Server,Entity,TEXT("waterlevel"),&Water,1,Error) ||
            !Read(Server,Entity,TEXT("super_damage_finished"),&Quad,1,Error) || !Read(Server,Entity,TEXT("movetype"),&Move,1,Error) ||
            !Read(Server,Entity,TEXT("deadflag"),&Dead,1,Error) || !Read(Server,Entity,TEXT("teleport_time"),&Teleport,1,Error) ||
            !Read(Server,Entity,TEXT("pausetime"),&Pause,1,Error) || !Read(Server,Entity,TEXT("fixangle"),&Fix,1,Error) ||
            !Vector(Server,Entity,TEXT("punchangle"),Punch,Error)) return false;
        if (Items<0 || Items>=16777216.f || Items!=FMath::FloorToFloat(Items) || Armor<0 || ArmorType<0 || ArmorType>1) return true;
        // Maximum unamplified self splash is 60 (50 in Quake III), plus five for
        // a hard landing.
        // Leave at least 25 health. Armor reduces health cost, never the boost.
        const float Hurts=Launcher().Hurts;
        const float Save=FMath::Min(Armor,FMath::CeilToFloat(ArmorType*Hurts));
        if (Health<45.f || Health-FMath::CeilToFloat(Hurts-Save)-5.f<25.f ||
            !(static_cast<uint32>(Items)&32u) || Ammo<1 || Water!=0 || Quad>Time || Move!=3 || Dead!=0 ||
            Teleport>Time || Pause>Time || Fix!=0 ||
            // Quake's shots go with the recoil; the others' only shake the view.
            (!FQuakeCUserMove::GetGame() && !Punch.IsNearlyZero(.001))) return true;
        // The prediction runs at the ordinary speed.
        if (FQuakeCUserMove::GetGame()==3 && FQuakeBotArms::Of(Entity).Has.haste>0.f) return true;
        const auto& Cvars=FQuakeCvars::Get();
        if (Cvars.GetFloat(TEXT("sv_gravity"))!=800.f || Cvars.GetFloat(TEXT("sv_maxspeed"))!=320.f ||
            Cvars.GetFloat(TEXT("sv_accelerate"))!=10.f || Cvars.GetFloat(TEXT("sv_friction"))!=4.f ||
            Cvars.GetFloat(TEXT("sv_stopspeed"))!=100.f || Cvars.GetFloat(TEXT("edgefriction"))!=2.f ||
            Cvars.GetFloat(TEXT("sv_nostep"))!=0.f || Cvars.GetFloat(TEXT("sv_maxvelocity"))<1000.f) return true;
        FQuakeCDefinition Gravity;
        if (Server.GetProgram().FindField(TEXT("gravity"),Gravity))
        { float Scale; if (!Read(Server,Entity,TEXT("gravity"),&Scale,1,Error)) return false; if (Scale!=0 && Scale!=1) return true; }
        bSafe=true; return true;
    }
    FQuakeCPlayerCommand Steer(const FVector& Origin,const FVector& Velocity,const FVector& Goal)
    {
        FQuakeCPlayerCommand Out;
        const FVector Delta=Goal-Origin;
        const double Yaw=FMath::Atan2(Delta.Y,Delta.X);
        Out.ViewAngles=FVector(0,FMath::RadiansToDegrees(Yaw),0);
        const FVector Desired=(FVector(Delta.X,Delta.Y,0)*4.0-FVector(Velocity.X,Velocity.Y,0)*.8).GetClampedToMaxSize(320.0);
        Out.ForwardMove=static_cast<float>(Desired.X*FMath::Cos(Yaw)+Desired.Y*FMath::Sin(Yaw));
        Out.SideMove=static_cast<float>(Desired.X*FMath::Sin(Yaw)-Desired.Y*FMath::Cos(Yaw));
        return Out;
    }
    // In the air. The other games' push there is slow to take hold but has no
    // cap, so it goes on what the fall will miss by, as after a jump pad.
    FQuakeCPlayerCommand SteerFlight(const FVector& Origin,const FVector& Velocity,const FVector& Goal)
    {
        if (!FQuakeCUserMove::GetGame()) return Steer(Origin,Velocity,Goal);
        FQuakeCPlayerCommand Out; const FVector Wish=FQuakeBotGeneratedNav::SteerFall(Origin,Velocity,Goal,800.0,true);
        const FVector Facing=Wish.IsNearlyZero() ? Goal-Origin : Wish;
        Out.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Facing.Y,Facing.X)),0);
        Out.ForwardMove=static_cast<float>(Wish.Size2D());
        return Out;
    }
    bool Floor(const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Point,FVector& Out,bool& bFound,FString& Error)
    {
        bFound=false; FQuakeCTraceResult Hit;
        if (!Trace.TraceEntityHull(Point+FVector(0,0,48),Point-FVector(0,0,48),Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction==1.f || Hit.HitEntity!=0 || Hit.PlaneNormal.Z<.9 || Hit.bInWater) return true;
        int32 Contents;
        if (!Trace.PointContents(Hit.EndPosition+FVector(0,0,-23),Contents,Error)) return false;
        if (Contents!=-1) return true;
        Out=Hit.EndPosition; bFound=true; return true;
    }
    struct FPredictionWorld : IQuakeCPlayerWalkWorld
    {
        const FQuakeCHullTrace& Trace; int32 Entity; const TArray<FBox>& Triggers;
        bool bUnsafe=false; TArray<FVector> Path;
        FPredictionWorld(const FQuakeCHullTrace& T,int32 E,const TArray<FBox>& Boxes): Trace(T),Entity(E),Triggers(Boxes) {}
        bool Sweep(const FQuakeCPlayerWalkState& State,const FVector& End,int32 Type,FQuakeCTraceResult& Out,FString& Error) override
        {
            if (!Trace.TraceEntityHull(State.Origin,End,State.Mins,State.Maxs,Type,Entity,Out,Error)) return false;
            const FBox Box(State.Origin.ComponentMin(Out.EndPosition)+Mins-FVector(2),State.Origin.ComponentMax(Out.EndPosition)+Maxs+FVector(2));
            for (const auto& Trigger : Triggers) if (Box.Intersect(Trigger)) bUnsafe=true;
            if (Out.bStartSolid || Out.bAllSolid || Out.bInWater || (Out.Fraction<1 && Out.HitEntity!=0)) bUnsafe=true;
            for (double X : {-15.0,0.0,15.0}) for (double Y : {-15.0,0.0,15.0})
            {
                bool bFree=false;
                if (!Trace.IsLineFreeOfHazards(State.Origin+FVector(X,Y,-23),Out.EndPosition+FVector(X,Y,-23),bFree,Error)) return false;
                if (!bFree) bUnsafe=true;
            }
            return true;
        }
        bool Impact(FQuakeCPlayerWalkState&,int32 Other,FString&) override { if (Other!=0) bUnsafe=true; return true; }
        bool Relink(FQuakeCPlayerWalkState&,FString&) override { return true; }
        bool IsBsp(int32 Other,bool& Out,FString&) override { Out=Other==0; return true; }
    };
    bool Predict(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Start,const FVector& End,
        float Delta,bool& bArrived,TArray<FVector>& Path,FString& Error)
    {
        bArrived=false; Path.Reset(); TArray<FBox> Triggers;
        if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Triggers,Error)) return false;
        const int32 UnsafeCount=Triggers.Num();
        // A quad picked up during the jump's first movement can amplify the
        // shot later in that very frame. Screen those touches until impact.
        FQuakeCDefinition ClassField;
        if (!Server.GetProgram().FindField(TEXT("classname"),ClassField)) { Error=TEXT("Rocket jump needs entity classes"); return false; }
        for (int32 Other=1; Other<Server.GetHost().GetEntityCount(); ++Other)
        {
            if (!Server.GetHost().IsAlive(Other)) continue;
            uint32 ClassWord;
            if (!Server.GetHost().ReadEntityField(Other,ClassField.Offset,1,&ClassWord,Error)) return false;
            if (Server.GetRuntime().GetString(static_cast<int32>(ClassWord))!=TEXT("item_artifact_super_damage")) continue;
            float Solid; if (!Read(Server,Other,TEXT("solid"),&Solid,1,Error)) return false;
            if (Solid!=1) continue;
            FVector Lower,Upper;
            if (!Vector(Server,Other,TEXT("absmin"),Lower,Error) || !Vector(Server,Other,TEXT("absmax"),Upper,Error)) return false;
            Triggers.Emplace(Lower,Upper);
        }
        FPredictionWorld World(Trace,Entity,Triggers);
        FQuakeCPlayerWalkState State; State.Entity=Entity; State.Origin=Start; State.Flags=OnGround;
        const FVector Direction=(End-Start).GetSafeNormal2D();
        const double Yaw=FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X));
        // Fire a little behind the takeoff point: the lift also carries the bot toward the landing.
        const FVector RocketDirection=-Direction*FMath::Cos(FMath::DegreesToRadians(80.0))+FVector(0,0,-FMath::Sin(FMath::DegreesToRadians(80.0)));
        FVector Rocket=FVector::ZeroVector; bool bExploded=false;
        const FLauncher Gun=Launcher(); const int32 Game=FQuakeCUserMove::GetGame();
        const FVector RocketStart=RocketDirection*Gun.Ahead+FVector(-Direction.Y,Direction.X,0)*Gun.Side+FVector(0,0,Gun.Raised);
        Path.Add(Start);
        for (int32 Frame=0; Frame<FMath::CeilToInt(2.5f/Delta); ++Frame)
        {
            FQuakeCPlayerCommand Command=SteerFlight(State.Origin,State.Velocity,End);
            if (Frame==0) { Command.ViewAngles=FVector(80,Yaw+180,0); Command.ForwardMove=-320.f; Command.SideMove=0; }
            FQuakeCUserMoveInput Input; Input.Velocity=State.Velocity; Input.ViewAngles=Command.ViewAngles;
            // W_FireRocket applies -2 pitch recoil after launch; ClientThink
            // decays it before deriving the next frame's movement axes.
            const double Punch=Frame>0 ? FMath::Min(0.0,-2.0+Frame*Delta*10.0) : 0.0;
            Input.BodyAngles=FVector(-(Command.ViewAngles.X+Punch)/3.0,Command.ViewAngles.Y,0);
            Input.ForwardMove=Command.ForwardMove; Input.SideMove=Command.SideMove; Input.bOnGround=(State.Flags&OnGround)!=0;
            // The others have left the ground before they accelerate.
            if (Frame==0 && Game) { Input.bOnGround=false; Input.Velocity.Z+=270; State.Flags&=~OnGround; }
            FQuakeCUserMoveConfig Config; Config.FrameTime=Delta;
            if (!FQuakeCUserMove::Accelerate(Input,Config,State.Velocity,Error)) return false;
            if (Frame==0 && !Game) { State.Velocity.Z+=270; State.Flags&=~OnGround; }
            // Quake III moves at the frame's average speed.
            State.Velocity.Z-=(Game==3 ? 400.0 : 800.0)*Delta;
            State.ViewAngles=Input.ViewAngles;
            if (!FQuakeCPlayerWalk::WalkMove(State,Delta,false,World,Error)) return false;
            if (Game==3 && !(State.Flags&OnGround)) State.Velocity.Z-=400.0*Delta;
            if (World.bUnsafe) return true;
            Path.Add(State.Origin);
            if (Frame==0) Rocket=State.Origin+RocketStart;
            if (!bExploded)
            {
                FQuakeCTraceResult Hit;
                if (!Trace.TraceEntityHull(Rocket,Rocket+RocketDirection*(Gun.Speed*(Frame==0 && Gun.Nudge>0.0 ? Gun.Nudge : Delta)),FVector::ZeroVector,FVector::ZeroVector,2,Entity,Hit,Error)) return false;
                if (Hit.bStartSolid || Hit.bAllSolid || Hit.bInWater) return true;
                Rocket=Hit.EndPosition;
                if (Hit.Fraction<1)
                {
                    if (Hit.HitEntity!=0 || Hit.PlaneNormal.Z<.9 || FVector::Dist2D(Rocket,Start)>24) return true;
                    // Stock CanDamage must be able to see the player from the
                    // blast. Requiring its first ray is conservative.
                    FQuakeCTraceResult Sight;
                    if (!Trace.TraceLine(Rocket,State.Origin,1,Entity,Sight,Error)) return false;
                    if (Sight.Fraction<1 || Sight.bStartSolid || Sight.bAllSolid) return true;
                    // A barrel or shootable brush can run arbitrary QuakeC
                    // and create another blast. Do not predict through that.
                    for (int32 Other=1; Other<Server.GetHost().GetEntityCount(); ++Other)
                    {
                        if (Other==Entity || !Server.GetHost().IsAlive(Other)) continue;
                        float Damageable;
                        if (!Read(Server,Other,TEXT("takedamage"),&Damageable,1,Error)) return false;
                        if (Damageable<=0) continue;
                        FVector Position,Lower,Upper;
                        if (!Vector(Server,Other,TEXT("origin"),Position,Error) || !Vector(Server,Other,TEXT("mins"),Lower,Error) ||
                            !Vector(Server,Other,TEXT("maxs"),Upper,Error)) return false;
                        if (FVector::DistSquared(Rocket,Position+(Lower+Upper)*.5)<=160.0*160.0) return true;
                    }
                    State.Velocity+=Push(Rocket,State.Origin);
                    bExploded=true;
                    Triggers.SetNum(UnsafeCount);
                }
                else if (Frame>8) return true;
            }
            if (Frame>2 && (State.Flags&OnGround))
            {
                bArrived=bExploded && FVector::Dist2D(State.Origin,End)<=(Game ? 32 : 16) && FMath::Abs(State.Origin.Z-End.Z)<=4;
                return true;
            }
            if (State.Origin.Z<Start.Z-32) return true;
        }
        return true;
    }
    bool ValidateTrajectory(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Start,
        const FVector& End,bool& bValid,TArray<FVector>& Path,FString& Error)
    {
        bValid=false; TArray<FVector> Coarse; bool bFine=false;
        if (!Predict(Server,Trace,Entity,Start,End,1.f/72.f,bFine,Path,Error)) return false;
        if (!bFine) return true;
        for (float Rate : {60.f,45.f,30.f})
        {
            bool bCoarse=false;
            if (!Predict(Server,Trace,Entity,Start,End,1.f/Rate,bCoarse,Coarse,Error)) return false;
            if (!bCoarse) return true;
        }
        bValid=true; return true;
    }
}

bool FQuakeBotRocketJump::Plan(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
    const FVector& InTarget,float Time,bool& bFound,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotRocketPlan);
    Reset(); Error.Reset(); bFound=false;
    if (!Trace.IsOwnedBy(Server) || Entity<2 || Entity>Server.GetMaxClients() || !Server.GetHost().IsAlive(Entity) ||
        Origin.ContainsNaN() || InTarget.ContainsNaN() || !FMath::IsFinite(Time)) return true;
    bool bSafe=false; if (!Ready(Server,Entity,Time,bSafe,Error)) return false; if (!bSafe) return true;
    float Flags; if (!Read(Server,Entity,TEXT("flags"),&Flags,1,Error)) return false;
    if (Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags) ||
        !(static_cast<int32>(Flags)&OnGround) || (static_cast<int32>(Flags)&2048)) return true;
    bool bStart=false,bEnd=false;
    if (!Floor(Trace,Entity,Origin,Start,bStart,Error) || !Floor(Trace,Entity,InTarget+FVector(0,0,24),Landing,bEnd,Error)) return false;
    if (!bStart || !bEnd || FVector::Dist(Start,Origin)>4 || Landing.Z-Start.Z<56 || Landing.Z-Start.Z>Launcher().Highest ||
        FVector::Dist2D(Start,Landing)<24 || FVector::Dist2D(Start,Landing)>Launcher().Furthest) return true;
    bool bValid=false;
    if (!ValidateTrajectory(Server,Trace,Entity,Start,Landing,bValid,Path,Error)) return false;
    if (!bValid) return true;
    Owner=&Server; World=&Trace; Client=Entity; Generation=Server.GetHost().GetEntityGeneration(Entity); Revision=Trace.GetWorldRevision();
    Target=InTarget; Started=LastTime=Time; bActive=true; bFound=true; return true;
}

bool FQuakeBotRocketJump::Advance(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
    float Time,FQuakeCPlayerCommand& Command,bool& bFinished,FString& Error)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotRocketAdvance);
    Error.Reset(); Command={}; bFinished=!bActive;
    auto Finish=[&](bool bSuccess,const TCHAR* Why) { Ending=Why; bActive=false; bSucceeded=bSuccess; bFinished=true; return true; };
    if (!bActive) return true;
    if (Owner!=&Server || World!=&Trace || Client!=Entity || Generation!=Server.GetHost().GetEntityGeneration(Entity) ||
        Revision!=Trace.GetWorldRevision() || !Server.GetHost().IsAlive(Entity) || !FMath::IsFinite(Time) ||
        Time<LastTime || Time-Started>5 || Origin.ContainsNaN()) return Finish(false,TEXT("took too long"));
    const float Delta=Time-LastTime; LastTime=Time;
    float Health,Flags,Water; FVector Velocity;
    if (!Read(Server,Entity,TEXT("health"),&Health,1,Error) || !Read(Server,Entity,TEXT("flags"),&Flags,1,Error) ||
        !Read(Server,Entity,TEXT("waterlevel"),&Water,1,Error) || !Vector(Server,Entity,TEXT("velocity"),Velocity,Error)) return false;
    if (Health<=0 || Water!=0 || Flags<0 || Flags>=16777216.f || Flags!=FMath::FloorToFloat(Flags)) return Finish(false,TEXT("dead or wet"));
    if (bLaunched)
    {
        Command=SteerFlight(Origin,Velocity,Landing);
        if (Time-Launched>.1f && (static_cast<int32>(Flags)&OnGround))
            return Finish(FVector::Dist2D(Origin,Landing)<=(FQuakeCUserMove::GetGame() ? 48 : 24) && FMath::Abs(Origin.Z-Landing.Z)<=8,TEXT("came down"));
        if (Time-Launched>2.5f || Origin.Z<Start.Z-48) return Finish(false,TEXT("fell"));
        return true;
    }
    if (Delta>1.f/30.f+.001f) return Finish(false,TEXT("slow frame"));
    bool bSafe=false; if (!Ready(Server,Entity,Time,bSafe,Error)) return false;
    if (!bSafe || (static_cast<int32>(Flags)&2048) || FVector::Dist(Origin,Start)>32) return Finish(false,!bSafe ? TEXT("not safe") : TEXT("moved off"));
    if (!(static_cast<int32>(Flags)&OnGround))
    {
        // Imported floor nodes can be half a unit above the actual hull floor.
        // Let that tiny settling fall finish, but never launch in the air.
        bReleased=true;
        if (FMath::Abs(Origin.Z-Start.Z)>4 || Time-Started>.25f) return Finish(false,TEXT("left the ground"));
        return true;
    }
    Command=Steer(Origin,Velocity,Start);
    // Quake II counts in eighths, and a gentle push the last few units back
    // is less than one a frame: it never comes to rest. The jump is reckoned
    // again from where the bot stands, so stopping near is enough.
    if (FQuakeCUserMove::GetGame()==2 && FVector::Dist2D(Origin,Start)<=16.0) Command.ForwardMove=Command.SideMove=0.f;
    float Weapon,AttackFinished;
    if (!Read(Server,Entity,TEXT("weapon"),&Weapon,1,Error) || !Read(Server,Entity,TEXT("attack_finished"),&AttackFinished,1,Error)) return false;
    const FQuakeBotArms Arms=FQuakeBotArms::Of(Entity);
    const bool bOut=Arms.IsQuakes() ? Weapon==32 : Arms.Has.weapon==Arms.Launcher();
    const bool bReady=Arms.IsQuakes() ? AttackFinished<=Time : Arms.Has.ready!=0;
    if (!bOut) Command.Impulse=Arms.IsQuakes() ? 7 : Arms.Gun(Arms.Launcher()).Impulse;
    const bool bWasReleased=bReleased; bReleased=true;
    if (!bWasReleased || !(static_cast<int32>(Flags)&JumpReleased) || !bOut || !bReady || Velocity.Size2D()>2 || FMath::Abs(Velocity.Z)>2) return true;
    bool bValid=false;
    if (!ValidateTrajectory(Server,Trace,Entity,Origin,Landing,bValid,Path,Error)) return false;
    if (!bValid) return Finish(false,TEXT("no longer lands"));
    Start=Origin;
    const FVector Direction=(Landing-Origin).GetSafeNormal2D();
    Command={}; Command.ViewAngles=FVector(80,FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X))+180,0);
    Command.ForwardMove=-320; Command.bJump=true; Command.bAttack=true;
    bLaunched=true; Launched=Time; return true;
}
