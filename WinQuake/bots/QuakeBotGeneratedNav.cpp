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
#include "QuakeBotGeneratedNav.h"
#include "QuakeBotDoubleJump.h"
#include "QuakeBotSteerFall.h"
#include "QuakeBotPickups.h"
#include "QuakeBotPlatforms.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCServer.h"
#include "../sv_bots.h"
#include "QuakeCPlayerWalk.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#endif
#include <queue>

namespace
{
    using FResult=FQuakeBotGeneratedNav::FResult;
    bool IsInertSupport(FQuakeCServer& Server,const FQuakeCHullTrace::FCapturedMapBrush& Brush,bool& bInert,FString& Error)
    {
        bInert=false; const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
        if (!Host.IsAlive(Brush.Entity) || Host.GetEntityGeneration(Brush.Entity)!=Brush.Generation) return true;
        auto Word=[&](const TCHAR* Name,uint32& Value) {
            FQuakeCDefinition Field;
            return Program.FindField(Name,Field) && Host.ReadEntityField(Brush.Entity,Field.Offset,1,&Value,Error);
        };
        auto Number=[&](const TCHAR* Name,float& Value) {
            uint32 W=0; if (!Word(Name,W)) return false; FMemory::Memcpy(&Value,&W,sizeof(W)); return FMath::IsFinite(Value);
        };
        auto ZeroVector=[&](const TCHAR* Name) {
            FQuakeCDefinition Field; uint32 Words[3]; float V[3];
            if (!Program.FindField(Name,Field) || !Host.ReadEntityField(Brush.Entity,Field.Offset,3,Words,Error)) return false;
            FMemory::Memcpy(V,Words,sizeof(V)); return V[0]==0.f && V[1]==0.f && V[2]==0.f;
        };
        uint32 Class=0,Model=0,Touch=0,Use=0;
        float Solid=0,Move=0,NextThink=0,Health=0,Damage=0;
        if (!Word(TEXT("classname"),Class) || !Word(TEXT("model"),Model) || !Word(TEXT("touch"),Touch) || !Word(TEXT("use"),Use) ||
            !Number(TEXT("solid"),Solid) || !Number(TEXT("movetype"),Move) || !Number(TEXT("nextthink"),NextThink) ||
            !Number(TEXT("health"),Health) || !Number(TEXT("takedamage"),Damage)) return Error.IsEmpty();
        if (Class>MAX_int32 || Model>MAX_int32 || Server.GetRuntime().GetString(int32(Class))!=TEXT("func_wall") ||
            Server.GetRuntime().GetString(int32(Model))!=FString::Printf(TEXT("*%d"),Brush.ModelIndex) ||
            Solid!=4.f || Move!=7.f || NextThink>0.f || Health!=0.f || Damage!=0.f ||
            !ZeroVector(TEXT("velocity")) || !ZeroVector(TEXT("avelocity")) || !ZeroVector(TEXT("angles"))) return Error.IsEmpty();
        const int32 Null=Program.FindFunction(TEXT("SUB_Null")),WallUse=Program.FindFunction(TEXT("func_wall_use"));
        bInert=(Touch==0 || (Null>0 && Touch==uint32(Null))) && (Use==0 || (WallUse>0 && Use==uint32(WallUse)));
        return true;
    }
    bool NearExclusion(const FVector& Start,const FVector& End,const TArray<FBox>& Exclusions)
    {
        FBox Path(ForceInit); const FVector Lower(-24,-24,-32),Upper(24,24,50);
        Path+=Start+Lower; Path+=Start+Upper; Path+=End+Lower; Path+=End+Upper;
        for (const FBox& Box : Exclusions) if (Path.Intersect(Box)) return true;
        return false;
    }
    bool FindFloor(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Around,FVector& Out,FString& Error,bool bAllowWater,double Depth=128)
    {
        const FVector Mins(-16,-16,-24),Maxs(16,16,32);
        for (double Rise : {48.0,32.0,16.0,0.0})
        {
            const FVector Start=Around+FVector(0,0,Rise); FQuakeCTraceResult Hit;
            if (!Trace.TraceWorldHull(Start,Around-FVector(0,0,Depth),Mins,Maxs,Hit,Error)) return false;
            if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction>=1.f || Hit.PlaneNormal.Z<.7) continue;
            if (Hit.bInWater)
            {
                if (!bAllowWater) continue;
                int32 Feet=0,Middle=0;
                if (!Trace.PointContents(Hit.EndPosition+FVector(0,0,-23),Feet,Error) ||
                    !Trace.PointContents(Hit.EndPosition+FVector(0,0,4),Middle,Error)) return false;
                if ((Feet!=-3 && Middle!=-3) || Feet< -3 || Middle< -3) continue;
            }
            Out=Hit.EndPosition; return true;
        }
        Error.Reset(); return false;
    }
    FIntVector Key(const FVector& Position)
    {
        return FIntVector(FMath::RoundToInt(Position.X/64.0),FMath::RoundToInt(Position.Y/64.0),FMath::RoundToInt(Position.Z/8.0));
    }
    // A floor under water joins the dry floor beside it at the surface's
    // height, which a swimmer reaches by rising and QuakeC's water jump over
    // the lip: a step the walk probes never try, as it is higher than any
    // stair. Without it a pool was a way in and not out: dm3's deep pool had
    // walks into it and no route back to the floor round its edge.
    template<typename FInsert>
    bool ConnectWaterExits(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FBox>& Exclusions,
        int32 Index,const FVector (&Directions)[4],const TMap<FIntVector,int32>& Indices,FInsert&& Insert)
    {
        const FVector Start=Result.Nodes[Index].Origin; FString Error; int32 Contents=0;
        if (!Trace.PointContents(Start-FVector(0,0,23),Contents,Error)) { Result.Error=Error; return false; }
        if (Contents!=-3) return true;
        // The surface over this floor, if open air lies above the water here.
        double Surface=TNumericLimits<double>::Max();
        for (double Rise=8.0; Rise<=1024.0; Rise+=8.0)
        {
            if (!Trace.PointContents(Start+FVector(0,0,Rise-23),Contents,Error)) { Result.Error=Error; return false; }
            if (Contents==-3) continue;
            if (Contents==-1) Surface=Start.Z-23+Rise;
            break;
        }
        if (Surface==TNumericLimits<double>::Max()) return true;
        for (const FVector& Direction : Directions)
        {
            // Dry floor only, found from just over the surface down: a hull
            // standing with its feet at the surface is 24 over it.
            const FVector Around(Start.X+Direction.X,Start.Y+Direction.Y,Surface+24.0); FVector End;
            if (!FindFloor(Trace,Around,End,Error,false)) { if (!Error.IsEmpty()) { Result.Error=Error; return false; } continue; }
            // A floor within a stair's reach the ordinary probes have joined.
            if (End.Z-Start.Z<=48.0 || NearExclusion(Start,End,Exclusions)) continue;
            if (const int32* Existing=Indices.Find(Key(End)))
            {
                if (FVector::DistSquared(Result.Nodes[*Existing].Origin,End)>1.0) { ++Result.Stats.KeyMismatches; continue; }
                if (Result.Nodes[Index].Links.Contains(*Existing)) continue;
            }
            bool bArrived=false,bSawWater=false; FBox Bounds(ForceInit);
            if (!FQuakeBotWalkProbe::SimulateSwim(Trace,Start,End,bArrived,bSawWater,Bounds,Error)) { Result.Error=Error; return false; }
            if (!bArrived || !bSawWater || !Bounds.IsValid) { ++Result.Stats.SimulationRejects; continue; }
            const FBox SafeBounds(Bounds.Min+FVector(-8,-8,-8),Bounds.Max+FVector(8,8,0));
            bool bExcluded=false;
            for (const FBox& Box : Exclusions) if (SafeBounds.Intersect(Box)) { bExcluded=true; break; }
            if (bExcluded) { ++Result.Stats.ExclusionRejects; continue; }
            const int32 Target=Insert(End);
            if (Target!=INDEX_NONE && Target!=Index && !Result.Nodes[Index].Links.Contains(Target))
            { Result.Nodes[Index].Links.Add(Target); Result.Nodes[Index].LinkBounds.Add(SafeBounds); ++Result.Stats.WaterExits; }
        }
        return true;
    }
    void ConnectTeleports(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FBox>& Exclusions,
        const TArray<FQuakeBotGeneratedNav::FTeleportTrigger>& Triggers,const TArray<FQuakeBotGeneratedNav::FTeleportDestination>& Destinations,
        const FQuakeBotGeneratedNav::FCancelRef& Cancel,bool bAllowWater)
    {
        int32 Matched=0,Near=0,Approaches=0,Added=0,Conditional=0;
        for (const auto& Trigger : Triggers)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            const FQuakeBotGeneratedNav::FTeleportDestination* Destination=nullptr; int32 Matches=0,SameBounds=0;
            for (const auto& D : Destinations) if (D.Name==Trigger.Target) { Destination=&D; ++Matches; }
            for (const FBox& Box : Exclusions)
                if (Box.Min.Equals(Trigger.Bounds.Min,.01) && Box.Max.Equals(Trigger.Bounds.Max,.01)) ++SameBounds;
            if (Matches!=1 || SameBounds!=1) continue;
            ++Matched; int32 Goal=INDEX_NONE; double Best=64.0*64.0;
            for (int32 I=0; I<Result.Nodes.Num(); ++I)
            {
                const FVector P=Result.Nodes[I].Origin; const double D=FVector::DistSquared2D(P,Destination->Origin);
                if (D<Best && FMath::Abs(P.Z-Destination->Origin.Z)<=96) { Goal=I; Best=D; }
            }
            if (Goal==INDEX_NONE) continue;
            ++Near; const FVector Center=Trigger.Bounds.GetCenter();
            for (int32 I=0; I<Result.Nodes.Num(); ++I)
            {
                if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
                auto& Node=Result.Nodes[I]; const FVector Start=Node.Origin;
                constexpr double Padding=FQuakeBotGeneratedNav::TeleportApproachPadding;
                if (I==Goal || Node.Links.Contains(Goal) || Node.TeleportLinks.Contains(Goal) ||
                    Start.X<Trigger.Bounds.Min.X-Padding || Start.X>Trigger.Bounds.Max.X+Padding ||
                    Start.Y<Trigger.Bounds.Min.Y-Padding || Start.Y>Trigger.Bounds.Max.Y+Padding ||
                    Start.Z+32<Trigger.Bounds.Min.Z || Start.Z-24>Trigger.Bounds.Max.Z) continue;
                ++Approaches; bool bArrived=false,bLiquid=false; FBox Bounds(ForceInit); FString Error;
                if (!FQuakeBotWalkProbe::Simulate(Trace,Start,FVector(Center.X,Center.Y,Start.Z),bArrived,Error,&bLiquid,&Bounds))
                { Result.Error=Error; return; }
                if (bLiquid)
                {
                    if (!bAllowWater) continue;
                    bool bSawWater=false;
                    if (!FQuakeBotWalkProbe::SimulateSwim(Trace,Start,FVector(Center.X,Center.Y,Start.Z),bArrived,bSawWater,Bounds,Error))
                    { Result.Error=Error; return; }
                    if (!bSawWater) continue;
                }
#if WITH_DEV_AUTOMATION_TESTS
                if (FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedTeleportDiagnostics")))
                    UE_LOG(LogTemp,Display,TEXT("Teleport %s approach %d %s to %s: arrived %d liquid %d bounds %d"),
                        *Trigger.Target,I,*Start.ToString(),*Center.ToString(),bArrived,bLiquid,Bounds.IsValid);
#endif
                if (!bArrived || !Bounds.IsValid) continue;
                Bounds=FBox(Bounds.Min+FVector(-8,-8,-8),Bounds.Max+FVector(8,8,0));
                bool bUnsafe=false;
                for (const FBox& Box : Exclusions)
                    if (!(Box.Min.Equals(Trigger.Bounds.Min,.01) && Box.Max.Equals(Trigger.Bounds.Max,.01)) && Bounds.Intersect(Box))
                    {
#if WITH_DEV_AUTOMATION_TESTS
                        if (FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedTeleportDiagnostics")))
                            UE_LOG(LogTemp,Display,TEXT("Teleport %s approach %d blocked by %s to %s"),*Trigger.Target,I,*Box.Min.ToString(),*Box.Max.ToString());
#endif
                        bUnsafe=true; break;
                    }
                // Keep simulated approaches even when captured entities block
                // them. The navigator requires the current trigger and solid
                // bounds to be clear before it can use a generated link.
                Node.TeleportLinks.Add(Goal); Node.TeleportBounds.Add(Bounds);
                Node.TeleportTriggers.Add(Trigger.Bounds); Node.TeleportDestinations.Add(Destination->Origin);
                Node.TeleportPads.Add(INDEX_NONE); ++Added;
                if (bUnsafe) ++Conditional;
            }
        }
        UE_LOG(LogTemp,Display,TEXT("Generated teleport links: %d triggers, %d unique destinations, %d near graph, %d approaches, %d links (%d initially obstructed)"),
            Triggers.Num(),Matched,Near,Approaches,Added,Conditional);
    }
    // A pad's flight, played out as the server will: the pad sets the velocity on
    // each frame the player meets it, and gravity has the rest.
    struct FFlightWorld : IQuakeCPlayerWalkWorld
    {
        explicit FFlightWorld(const FQuakeCHullTrace::FStaticSnapshot& InTrace) : Trace(InTrace) {}
        bool Sweep(const FQuakeCPlayerWalkState& State,const FVector& End,int32,FQuakeCTraceResult& Out,FString& Error) override
        { return Trace.TraceWorldHull(State.Origin,End,State.Mins,State.Maxs,Out,Error); }
        bool Impact(FQuakeCPlayerWalkState&,int32,FString&) override { return true; }
        bool Relink(FQuakeCPlayerWalkState&,FString&) override { return true; }
        bool IsBsp(int32 Hit,bool& Out,FString&) override { Out=Hit==0; return true; }
        const FQuakeCHullTrace::FStaticSnapshot& Trace;
    };
    enum class EFlight { Lost,Landed,NextPad };
    // From Start, touching Pad. To the floor, thrown on by any pad met on the way
    // and steered as the navigator steers; or, not steered, to the first of either.
    bool Fly(const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FQuakeBotGeneratedNav::FPad>& Pads,const TArray<FBox>& Exclusions,
        const FVector& Start,int32 Pad,bool bSteer,float Frame,EFlight& Out,FVector& End,FString& Error)
    {
        constexpr double Longest=8.0;
        Out=EFlight::Lost; FFlightWorld World(Trace); FQuakeCPlayerWalkState State; State.Origin=Start; State.Velocity=Pads[Pad].Velocity;
        int32 Last=Pad;
        for (int32 Index=0; Index<Longest/Frame; ++Index)
        {
            if (bSteer)
            {
                const FVector Wish=FQuakeBotGeneratedNav::SteerFall(State.Origin,State.Velocity,Pads[Last].Aim,Pads[Last].Gravity,Pads[Last].bFlight);
                if (Pads[Last].bFlight)
                {
                    const FVector Way=Wish.GetSafeNormal2D(); const double Speed=Wish.Size2D(),Add=Speed-FVector::DotProduct(State.Velocity,Way);
                    if (Add>0.0) State.Velocity+=Way*FMath::Min(Add,Speed*Frame);
                }
                else
                {
                    FQuakeCUserMoveInput Input; Input.Velocity=State.Velocity; Input.bOnGround=false;
                    Input.BodyAngles=Input.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Wish.Y,Wish.X)),0);
                    Input.ForwardMove=static_cast<float>(Wish.Size2D());
                    FQuakeCUserMoveConfig Config; Config.FrameTime=Frame; FVector Next;
                    if (!FQuakeCUserMove::Accelerate(Input,Config,Next,Error)) return false;
                    State.Velocity=Next;
                }
            }
            State.Velocity.Z-=Pads[Last].Gravity*Frame;
            if (!FQuakeCPlayerWalk::WalkMove(State,Frame,false,World,Error)) return false;
            const FBox Hull(State.Origin+State.Mins,State.Origin+State.Maxs);
            int32 Met=INDEX_NONE;
            for (int32 I=0; I<Pads.Num(); ++I) if (Pads[I].Bounds.Intersect(Hull)) Met=I;
            if (Met!=INDEX_NONE)
            {
                if (Met!=Pad && !bSteer) { Out=EFlight::NextPad; End=State.Origin; return true; }
                Last=Met; State.Velocity=Pads[Met].Velocity; continue;
            }
            for (const FBox& Box : Exclusions)
                if (Box.Intersect(Hull) && !Pads.ContainsByPredicate([&](const auto& Other) {
                    return Box.Min.Equals(Other.Bounds.Min,.01) && Box.Max.Equals(Other.Bounds.Max,.01); })) return true;
            int32 Contents=0;
            if (!Trace.PointContents(State.Origin-FVector(0,0,23),Contents,Error)) return false;
            if (Contents!=-1) return true;
            if ((State.Flags&512)!=0) { Out=EFlight::Landed; End=State.Origin; return true; }
        }
        return true;
    }
    // A player in the middle of a pad: on its floor, which may be too steep to
    // stand on, or in the air if it hangs there.
    bool PlaceOnPad(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FBox& Bounds,FVector& Out,FString& Error)
    {
        const FVector Center=Bounds.GetCenter(),Mins(-16,-16,-24),Maxs(16,16,32);
        for (double Z=Bounds.Max.Z+32.0; Z>=Bounds.Min.Z; Z-=8.0)
        {
            const FVector From(Center.X,Center.Y,Z); FQuakeCTraceResult Hit;
            if (!Trace.TraceWorldHull(From,FVector(Center.X,Center.Y,FMath::Min(Z,Center.Z)),Mins,Maxs,Hit,Error)) return false;
            if (Hit.bStartSolid || Hit.bAllSolid) continue;
            Out=Hit.EndPosition; return Bounds.Intersect(FBox(Out+Mins-FVector(1,1,1),Out+Maxs+FVector(1,1,1)));
        }
        return false;
    }
    // Walks from Start at the middle of a pad until the player meets it.
    bool WalkOntoPad(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FBox& Bounds,float Frame,
        bool& bMeets,FVector& Out,FBox& Path,FString& Error)
    {
        bMeets=false; FFlightWorld World(Trace); FQuakeCPlayerWalkState State; State.Origin=Start; State.Flags=512;
        const FVector Center=Bounds.GetCenter();
        for (int32 Index=0; Index<2.f/Frame; ++Index)
        {
            const FBox Hull(State.Origin+State.Mins,State.Origin+State.Maxs); Path+=Hull;
            if (Bounds.Intersect(Hull)) { bMeets=true; Out=State.Origin; return true; }
            if ((State.Flags&512)==0 && State.Origin.Z<Start.Z-32.0) return true;
            int32 Contents=0;
            if (!Trace.PointContents(State.Origin-FVector(0,0,23),Contents,Error)) return false;
            if (Contents!=-1) return true;
            // As the navigator walks at a teleporter.
            FQuakeCUserMoveInput Input; Input.Velocity=State.Velocity; Input.bOnGround=(State.Flags&512)!=0; Input.ForwardMove=220.f;
            Input.BodyAngles=Input.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Center.Y-State.Origin.Y,Center.X-State.Origin.X)),0);
            FQuakeCUserMoveConfig Config; Config.FrameTime=Frame; FVector Next;
            if (!FQuakeCUserMove::Accelerate(Input,Config,Next,Error)) return false;
            State.Velocity=Next; State.Velocity.Z-=800.0*Frame;
            if (!FQuakeCPlayerWalk::WalkMove(State,Frame,false,World,Error)) return false;
        }
        return true;
    }
    // Finds each pad's Aim, and the floors about both ends for the graph to grow from.
    bool PreparePads(const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FBox>& Exclusions,FResult& Result,TArray<FVector>& Seeds)
    {
        for (int32 I=0; I<Result.Pads.Num(); ++I)
        {
            auto& Pad=Result.Pads[I]; FVector Start,End; EFlight Flight=EFlight::Lost;
            if (!PlaceOnPad(Trace,Pad.Bounds,Start,Result.Error))
            { if (!Result.Error.IsEmpty()) return false; Pad.Aim=Pad.Bounds.GetCenter(); continue; }
            if (!Fly(Trace,Result.Pads,Exclusions,Start,I,false,1.f/72.f,Flight,End,Result.Error)) return false;
            if (Flight==EFlight::Lost) { Pad.Aim=Start; continue; }
            Pad.Aim=End;
            if (Flight==EFlight::Landed) Seeds.Add(End);
            const FVector Out=Pad.Bounds.GetExtent()+FVector(56,56,0);
            for (const FVector& Side : {FVector(Out.X,0,0),FVector(-Out.X,0,0),FVector(0,Out.Y,0),FVector(0,-Out.Y,0)}) Seeds.Add(Start+Side);
        }
        return true;
    }
    void ConnectPads(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FBox>& Exclusions,
        const FQuakeBotGeneratedNav::FCancelRef& Cancel)
    {
        int32 Used=0,Added=0;
        for (int32 PadIndex=0; PadIndex<Result.Pads.Num(); ++PadIndex)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            const auto& Pad=Result.Pads[PadIndex]; FVector Middle,Landing; EFlight Flight=EFlight::Lost;
            if (!PlaceOnPad(Trace,Pad.Bounds,Middle,Result.Error)) { if (!Result.Error.IsEmpty()) return; continue; }
            if (!Fly(Trace,Result.Pads,Exclusions,Middle,PadIndex,true,1.f/72.f,Flight,Landing,Result.Error)) return;
            if (Flight!=EFlight::Landed) continue;
            // The nearest of the graph's nodes that can be walked to from there.
            struct FNear { int32 Node; double Distance; };
            TArray<FNear> Near;
            for (int32 I=0; I<Result.Nodes.Num(); ++I)
            {
                const FVector Delta=Result.Nodes[I].Origin-Landing;
                if (Delta.SizeSquared2D()<=128.0*128.0 && FMath::Abs(Delta.Z)<=40.0) Near.Add({I,Delta.SizeSquared()});
            }
            Near.Sort([](const FNear& A,const FNear& B) { return A.Distance==B.Distance ? A.Node<B.Node : A.Distance<B.Distance; });
            int32 Goal=INDEX_NONE;
            for (int32 I=0; I<FMath::Min(Near.Num(),12) && Goal==INDEX_NONE; ++I)
            {
                bool bArrived=false,bLiquid=false; FBox Bounds(ForceInit);
                const FVector To=Result.Nodes[Near[I].Node].Origin;
                if (!FQuakeBotWalkProbe::Simulate(Trace,Landing,To,bArrived,Result.Error,&bLiquid,&Bounds)) return;
                if (bArrived && !bLiquid && !NearExclusion(Landing,To,Exclusions)) Goal=Near[I].Node;
            }
            if (Goal==INDEX_NONE) continue;
            const int32 Before=Added;
            for (int32 I=0; I<Result.Nodes.Num(); ++I)
            {
                if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
                auto& Node=Result.Nodes[I]; const FVector Start=Node.Origin;
                constexpr double Padding=FQuakeBotGeneratedNav::TeleportApproachPadding;
                if (I==Goal || Node.Links.Contains(Goal) || Node.TeleportLinks.Contains(Goal) ||
                    Start.X<Pad.Bounds.Min.X-Padding || Start.X>Pad.Bounds.Max.X+Padding ||
                    Start.Y<Pad.Bounds.Min.Y-Padding || Start.Y>Pad.Bounds.Max.Y+Padding ||
                    Start.Z+32<Pad.Bounds.Min.Z || Start.Z-24>Pad.Bounds.Max.Z) continue;
                // The pad throws whoever touches it, so where from depends on the
                // way there. From this node and from beside it, at a fast frame
                // rate and a slow one, all have to come down in the same place.
                FBox Bounds(ForceInit); Bounds+=Start+FVector(-16,-16,-24); Bounds+=Start+FVector(16,16,32);
                const FVector Ahead=(Pad.Bounds.GetCenter()-Start).GetSafeNormal2D(),Side(-Ahead.Y*12.0,Ahead.X*12.0,0);
                bool bLands=true;
                for (const double Aside : {0.0,-1.0,1.0})
                {
                    FVector From; if (!FindFloor(Trace,Start+Side*Aside,From,Result.Error,false)) { if (!Result.Error.IsEmpty()) return; continue; }
                    if (FMath::Abs(From.Z-Start.Z)>16.0) continue;
                    for (const float Frame : {1.f/72.f,1.f/30.f})
                    {
                        bool bMeets=false; FVector At,End;
                        if (!WalkOntoPad(Trace,From,Pad.Bounds,Frame,bMeets,At,Bounds,Result.Error)) return;
                        if (!bMeets) { bLands=false; break; }
                        if (!Fly(Trace,Result.Pads,Exclusions,At,PadIndex,true,Frame,Flight,End,Result.Error)) return;
                        if (Flight!=EFlight::Landed || FVector::DistSquared2D(End,Landing)>112.0*112.0 || FMath::Abs(End.Z-Landing.Z)>40.0) { bLands=false; break; }
                    }
                    if (!bLands) break;
                }
                if (!bLands) continue;
                Node.TeleportLinks.Add(Goal); Node.TeleportBounds.Add(FBox(Bounds.Min+FVector(-8,-8,-8),Bounds.Max+FVector(8,8,0)));
                Node.TeleportTriggers.Add(Pad.Bounds); Node.TeleportDestinations.Add(Landing); Node.TeleportPads.Add(PadIndex); ++Added;
            }
            if (Added>Before) ++Used;
        }
        UE_LOG(LogTemp,Display,TEXT("Generated jump-pad links: %d of %d pads, %d links"),Used,Result.Pads.Num(),Added);
    }
    void ConnectPlatforms(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FBox>& Exclusions,
        const TArray<FQuakeBotGeneratedNav::FPlatform>& Platforms,const FQuakeBotGeneratedNav::FCancelRef& Cancel)
    {
        int32 Added=0;
        for (int32 PlatformIndex=0; PlatformIndex<FMath::Min(Platforms.Num(),128); ++PlatformIndex)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            const auto& Platform=Platforms[PlatformIndex]; const FBox& Brush=Platform.Brush.Bounds; const FBox& Trigger=Platform.TriggerBounds;
            if (!Brush.IsValid || !Trigger.IsValid || Platform.Brush.ModelIndex<=0 || Platform.Brush.Entity<=0 || Platform.Brush.Generation==0 ||
                Platform.Trigger<=0 || Platform.TriggerGeneration==0 ||
                Brush.Min.ContainsNaN() || Brush.Max.ContainsNaN() || Trigger.Min.ContainsNaN() || Trigger.Max.ContainsNaN() ||
                Brush.Min.GetAbsMax()>1000000.0 || Brush.Max.GetAbsMax()>1000000.0 || Trigger.Min.GetAbsMax()>1000000.0 || Trigger.Max.GetAbsMax()>1000000.0 ||
                Brush.Min.X>Brush.Max.X || Brush.Min.Y>Brush.Max.Y || Brush.Min.Z>Brush.Max.Z ||
                Trigger.Min.X>Trigger.Max.X || Trigger.Min.Y>Trigger.Max.Y || Trigger.Min.Z>Trigger.Max.Z ||
                Platform.Brush.Origin.ContainsNaN() || Platform.BottomOrigin.ContainsNaN() || Platform.TopOrigin.ContainsNaN() ||
                Platform.Brush.Origin.GetAbsMax()>1000000.0 || Platform.BottomOrigin.GetAbsMax()>1000000.0 || Platform.TopOrigin.GetAbsMax()>1000000.0 ||
                FMath::Abs(Platform.TopOrigin.X-Platform.BottomOrigin.X)>.01 || FMath::Abs(Platform.TopOrigin.Y-Platform.BottomOrigin.Y)>.01 ||
                Platform.TopOrigin.Z<=Platform.BottomOrigin.Z || Platform.TopOrigin.Z-Platform.BottomOrigin.Z>FQuakeBotGeneratedNav::MaxPlatformTravel) continue;
            const FVector Center=Brush.GetCenter();
            const FVector Board(Center.X,Center.Y,Brush.Max.Z+Platform.BottomOrigin.Z-Platform.Brush.Origin.Z+23.0);
            const FVector Exit(Center.X,Center.Y,Brush.Max.Z+Platform.TopOrigin.Z-Platform.Brush.Origin.Z+23.0);
            FBox Ride(ForceInit); Ride+=Board+FVector(-16,-16,-24); Ride+=Board+FVector(16,16,32);
            Ride+=Exit+FVector(-16,-16,-24); Ride+=Exit+FVector(16,16,32);
            auto Safe=[&](const FBox& Bounds) {
                int32 OwnBrush=0,OwnTrigger=0;
                for (const FBox& Box : Exclusions)
                {
                    if (Box.Min.Equals(Brush.Min,.01) && Box.Max.Equals(Brush.Max,.01)) { ++OwnBrush; continue; }
                    if (Box.Min.Equals(Trigger.Min,.01) && Box.Max.Equals(Trigger.Max,.01)) { ++OwnTrigger; continue; }
                    if (Bounds.Intersect(Box)) return false;
                }
                return OwnBrush==1 && OwnTrigger==1;
            };
            if (!Safe(Ride))
            {
#if WITH_DEV_AUTOMATION_TESTS
                if (FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedPlatformDiagnostics")))
                    UE_LOG(LogTemp,Display,TEXT("Platform %d rejected ride bounds %s to %s"),Platform.Brush.Entity,*Ride.Min.ToString(),*Ride.Max.ToString());
#endif
                continue;
            }
            int32 Low=INDEX_NONE,High=INDEX_NONE,LowTested=0,HighTested=0,LowArrived=0,HighArrived=0; FBox Approach(ForceInit),Departure(ForceInit);
            for (int32 I=0; I<Result.Nodes.Num() && (Low==INDEX_NONE || High==INDEX_NONE); ++I)
            {
                if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
                const FVector P=Result.Nodes[I].Origin;
                for (int32 Which=0; Which<2; ++Which)
                {
                    if ((Which==0 && (Low!=INDEX_NONE || LowTested>=128)) || (Which==1 && (High!=INDEX_NONE || HighTested>=128))) continue;
                    const FVector Deck=Which==0 ? Board : Exit,Pose=Which==0 ? Platform.BottomOrigin : Platform.TopOrigin;
                    if (FVector::DistSquared2D(P,Deck)>192.0*192.0 || FMath::Abs(P.Z-Deck.Z)>16) continue;
                    if (Which==0) ++LowTested; else ++HighTested;
                    bool bArrived=false,bLiquid=false; FBox Bounds(ForceInit); FString Error; FVector Last=FVector::ZeroVector;
                    if (!FQuakeBotWalkProbe::SimulateOnBrush(Trace,Platform.Brush.ModelIndex,Pose,Which==0 ? P : Deck,
                        Which==0 ? Deck : P,bArrived,Error,&bLiquid,&Bounds,&Last)) { Result.Error=Error; return; }
#if WITH_DEV_AUTOMATION_TESTS
                    if (FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedPlatformDiagnostics")))
                        UE_LOG(LogTemp,Display,TEXT("Platform %d %s candidate %d from %s to %s stopped %s arrived %d liquid %d"),
                            Platform.Brush.Entity,Which==0 ? TEXT("boarding") : TEXT("exit"),I,*(Which==0 ? P : Deck).ToString(),
                            *(Which==0 ? Deck : P).ToString(),*Last.ToString(),bArrived,bLiquid);
#endif
                    if (!bArrived || bLiquid || !Bounds.IsValid) continue;
                    if (Which==0) ++LowArrived; else ++HighArrived;
                    Bounds=FBox(Bounds.Min+FVector(-8,-8,-8),Bounds.Max+FVector(8,8,0));
                    if (!Safe(Bounds)) continue;
                    if (Which==0) { Low=I; Approach=Bounds; } else { High=I; Departure=Bounds; }
                }
            }
            if (Low==INDEX_NONE || High==INDEX_NONE || Low==High || Result.Nodes[Low].Links.Contains(High) ||
                Result.Nodes[Low].TeleportLinks.Contains(High))
            {
#if WITH_DEV_AUTOMATION_TESTS
                if (FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedPlatformDiagnostics")))
                    UE_LOG(LogTemp,Display,TEXT("Platform %d missing link: low %d high %d probes %d/%d arrived %d/%d"),Platform.Brush.Entity,Low,High,LowTested,HighTested,LowArrived,HighArrived);
#endif
                continue;
            }
            bool bDuplicate=false; for (const auto& Existing : Result.Nodes[Low].PlatformLinks) if (Existing.Target==High) bDuplicate=true;
            if (bDuplicate) continue;
            FQuakeBotGeneratedNav::FPlatformLink Link; Link.Target=High; Link.Platform=Platform; Link.Board=Board; Link.Exit=Exit;
            Link.ApproachBounds=Approach; Link.ExitBounds=Departure; Link.RideBounds=Ride;
            Result.Nodes[Low].PlatformLinks.Add(MoveTemp(Link)); ++Added;
#if WITH_DEV_AUTOMATION_TESTS
            if (FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedPlatformDiagnostics")))
                UE_LOG(LogTemp,Display,TEXT("Platform %d connects %d -> %d after %d/%d probes"),Platform.Brush.Entity,Low,High,LowTested,HighTested);
#endif
        }
        UE_LOG(LogTemp,Display,TEXT("Generated platform links: %d platforms, %d links"),Platforms.Num(),Added);
    }
    // Retain screened crossings between disconnected components even when a
    // captured entity occupies the path. The normal generated-link guard
    // checks the current trigger and solid bounds before admitting the link.
    void ConnectConditionalWalks(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,
        const TArray<FBox>& Exclusions,const FQuakeBotGeneratedNav::FCancelRef& Cancel)
    {
        if (Exclusions.IsEmpty()) return;
        const int32 Count=Result.Nodes.Num(); TArray<int32> Parent; Parent.Reserve(Count);
        for (int32 I=0; I<Count; ++I) Parent.Add(I);
        auto Root=[&](int32 I) { while (Parent[I]!=I) { Parent[I]=Parent[Parent[I]]; I=Parent[I]; } return I; };
        for (int32 I=0; I<Count; ++I) for (int32 Target : Result.Nodes[I].Links)
        { const int32 A=Root(I),B=Root(Target); if (A!=B) Parent[B]=A; }
        struct FPair { int32 A,B; double Distance; }; TArray<FPair> Pairs;
        for (int32 A=0; A<Count && Pairs.Num()<65536; ++A)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            for (int32 B=A+1; B<Count && Pairs.Num()<65536; ++B)
            {
                if (Root(A)==Root(B)) continue;
                const FVector Start=Result.Nodes[A].Origin,End=Result.Nodes[B].Origin;
                const double Distance=FVector::DistSquared2D(Start,End);
                if (Distance>160.0*160.0 || FMath::Abs(Start.Z-End.Z)>64 || !NearExclusion(Start,End,Exclusions)) continue;
                Pairs.Add({A,B,Distance});
            }
        }
        Pairs.Sort([](const FPair& A,const FPair& B) { return A.Distance<B.Distance; });
        int32 Added=0;
        for (int32 I=0; I<FMath::Min(Pairs.Num(),1024) && Added<256; ++I)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            for (int32 Direction=0; Direction<2 && Added<256; ++Direction)
            {
                const int32 From=Direction==0 ? Pairs[I].A : Pairs[I].B,To=Direction==0 ? Pairs[I].B : Pairs[I].A;
                // Uphill predictions over these longer gaps are not yet
                // validated against real clients; admit level/downhill only.
                if (Result.Nodes[To].Origin.Z>Result.Nodes[From].Origin.Z+1.0)
                {
#if WITH_DEV_AUTOMATION_TESTS
                    if (!FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedSurveyUphill")) ||
                        Result.Nodes[To].Origin.Z>Result.Nodes[From].Origin.Z+32.1) continue;
#else
                    continue;
#endif
                }
                bool Arrived=false,Liquid=false; FBox Bounds(ForceInit); FString Error;
                if (!FQuakeBotWalkProbe::Simulate(Trace,Result.Nodes[From].Origin,Result.Nodes[To].Origin,Arrived,Error,&Liquid,&Bounds))
                { Result.Error=Error; return; }
                if (!Arrived || Liquid || !Bounds.IsValid) continue;
                Bounds=FBox(Bounds.Min+FVector(-8,-8,-8),Bounds.Max+FVector(8,8,0));
                Result.Nodes[From].Links.Add(To); Result.Nodes[From].LinkBounds.Add(Bounds); ++Added;
            }
        }
        UE_LOG(LogTemp,Display,TEXT("Generated conditional walks: %d candidates, %d links"),Pairs.Num(),Added);
    }
    void ConnectSupports(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FVector>& Seeds,
        const TArray<FBox>& Exclusions,const TArray<FQuakeCHullTrace::FCapturedMapBrush>& Supports,int32 MaxNodes,
        const FQuakeBotGeneratedNav::FCancelRef& Cancel)
    {
        Result.Supports=Supports;
        int32 AddedNodes=0,AddedLinks=0,TotalLinks=0;
        for (const auto& Node : Result.Nodes) TotalLinks+=Node.Links.Num()+Node.TeleportLinks.Num()+Node.PlatformLinks.Num();
        const FVector Mins(-16,-16,-24),Maxs(16,16,32);
        for (int32 SupportIndex=0; SupportIndex<Supports.Num(); ++SupportIndex)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            const auto& Brush=Supports[SupportIndex];
            auto Safe=[&](const FBox& Bounds) {
                int32 Own=0;
                for (const FBox& Box : Exclusions)
                {
                    if (Box.Min.Equals(Brush.Bounds.Min,.01) && Box.Max.Equals(Brush.Bounds.Max,.01)) { ++Own; continue; }
                    if (Bounds.Intersect(Box)) return false;
                }
                return Own==1;
            };
            TArray<int32> Anchors;
            auto AddAnchor=[&](const FVector& Around) {
                if (Anchors.Num()>=32) return true;
                for (double Rise : {48.0,32.0,16.0,0.0})
                {
                    FQuakeCTraceResult Hit;
                    if (!Trace.TraceWorldAndModelHull(Brush.ModelIndex,Brush.Origin,Around+FVector(0,0,Rise),Around-FVector(0,0,128),Mins,Maxs,Hit,Result.Error)) return false;
                    if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction>=1.f || Hit.PlaneNormal.Z<.7 || Hit.HitEntity!=1 || Hit.bInWater) continue;
                    const FVector Floor=Hit.EndPosition;
                    if (!Safe(FBox(Floor+FVector(-24,-24,-32),Floor+FVector(24,24,50)))) return true;
                    int32 Index=INDEX_NONE;
                    for (int32 I=0; I<Result.Nodes.Num(); ++I) if (Result.Nodes[I].Origin.Equals(Floor,1.0)) { Index=I; break; }
                    if (Index==INDEX_NONE)
                    {
                        if (Result.Nodes.Num()>=MaxNodes) { Result.bLimited=true; return true; }
                        Index=Result.Nodes.Add({Floor,{}}); ++AddedNodes;
                    }
                    Anchors.AddUnique(Index); return true;
                }
                return true;
            };
            // Authored spawns and pickups have first claim on the bounded
            // samples. A real combined hull trace finds ground, never absmax.
            for (const FVector& Seed : Seeds)
            {
                if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
                if (Seed.X<Brush.Bounds.Min.X-24 || Seed.X>Brush.Bounds.Max.X+24 ||
                    Seed.Y<Brush.Bounds.Min.Y-24 || Seed.Y>Brush.Bounds.Max.Y+24 ||
                    Seed.Z<Brush.Bounds.Min.Z-64 || Seed.Z>Brush.Bounds.Max.Z+160) continue;
                if (!AddAnchor(Seed)) return;
            }
            const FVector Center=Brush.Bounds.GetCenter();
            if (!AddAnchor(FVector(Center.X,Center.Y,Brush.Bounds.Max.Z+24))) return;
            for (int32 Ring=1; Ring<=4 && Anchors.Num()<32; ++Ring)
                for (int32 X=-Ring; X<=Ring && Anchors.Num()<32; ++X) for (int32 Y=-Ring; Y<=Ring && Anchors.Num()<32; ++Y)
                {
                    if (FMath::Max(FMath::Abs(X),FMath::Abs(Y))!=Ring) continue;
                    if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
                    const FVector P(Center.X+X*64,Center.Y+Y*64,Brush.Bounds.Max.Z+24);
                    if (P.X<Brush.Bounds.Min.X || P.X>Brush.Bounds.Max.X || P.Y<Brush.Bounds.Min.Y || P.Y>Brush.Bounds.Max.Y) continue;
                    if (!AddAnchor(P)) return;
                }
            struct FPair { int32 From,To; double Distance; }; TArray<FPair> Pairs;
            for (int32 Anchor : Anchors) for (int32 Other=0; Other<Result.Nodes.Num(); ++Other)
            {
                if (Other==Anchor || (Anchors.Contains(Other) && Other<Anchor)) continue;
                const FVector Delta=Result.Nodes[Other].Origin-Result.Nodes[Anchor].Origin;
                if (Delta.SizeSquared2D()>192.0*192.0 || FMath::Abs(Delta.Z)>128 || Delta.SizeSquared()<8.0*8.0) continue;
                Pairs.Add({Anchor,Other,Delta.SizeSquared()});
            }
            Pairs.Sort([](const FPair& A,const FPair& B) { return A.Distance==B.Distance ? (A.From==B.From ? A.To<B.To : A.From<B.From) : A.Distance<B.Distance; });
            int32 Probes=0,Links=0;
            for (const FPair& Pair : Pairs)
            {
                for (int32 Reverse=0; Reverse<2 && Probes<512 && Links<256 && TotalLinks<60000; ++Reverse)
                {
                    if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
                    const int32 From=Reverse ? Pair.To : Pair.From,To=Reverse ? Pair.From : Pair.To;
                    auto& Node=Result.Nodes[From];
                    if (Node.Links.Contains(To) || Node.TeleportLinks.Contains(To) ||
                        Node.PlatformLinks.ContainsByPredicate([To](const auto& Link) { return Link.Target==To; })) continue;
                    bool Arrived=false,Liquid=false; FBox Bounds(ForceInit); ++Probes;
                    if (!FQuakeBotWalkProbe::SimulateOnBrush(Trace,Brush.ModelIndex,Brush.Origin,Node.Origin,Result.Nodes[To].Origin,
                        Arrived,Result.Error,&Liquid,&Bounds)) return;
                    if (!Arrived || Liquid || !Bounds.IsValid) continue;
                    const FBox SafeBounds(Bounds.Min+FVector(-8,-8,-8),Bounds.Max+FVector(8,8,0));
                    if (!Safe(SafeBounds)) continue;
                    while (Node.LinkSupports.Num()<Node.Links.Num()) Node.LinkSupports.Add(INDEX_NONE);
                    Node.Links.Add(To); Node.LinkBounds.Add(SafeBounds); Node.LinkSupports.Add(SupportIndex);
                    ++Links; ++TotalLinks; ++AddedLinks;
                }
                if (Probes>=512 || Links>=256 || TotalLinks>=60000) break;
            }
        }
        UE_LOG(LogTemp,Display,TEXT("Generated stationary supports: %d brushes, %d nodes, %d links"),Supports.Num(),AddedNodes,AddedLinks);
    }
    // One number for each set of nodes that all lead to one another.
    void FindParts(const TArray<FQuakeBotGeneratedNav::FNode>& Nodes,TArray<int32>& Part,int32& Parts)
    {
        struct FVisit { int32 Node,Next; };
        const int32 Num=Nodes.Num(); int32 Time=0; Parts=0;
        TArray<int32> Order,Low,Open; TArray<FVisit> Stack;
        Part.Init(INDEX_NONE,Num); Order.Init(INDEX_NONE,Num); Low.Init(0,Num);
        auto Out=[&](const FQuakeBotGeneratedNav::FNode& Node,int32 I) {
            if (I<Node.Links.Num()) return Node.Links[I];
            I-=Node.Links.Num(); if (I<Node.TeleportLinks.Num()) return Node.TeleportLinks[I];
            I-=Node.TeleportLinks.Num(); if (I<Node.PlatformLinks.Num()) return Node.PlatformLinks[I].Target;
            I-=Node.PlatformLinks.Num(); return I<Node.Jumps.Num() ? Node.Jumps[I].Target : int32(INDEX_NONE);
        };
        for (int32 Root=0; Root<Num; ++Root)
        {
            if (Order[Root]!=INDEX_NONE) continue;
            Order[Root]=Low[Root]=Time++; Open.Add(Root); Stack.Add({Root,0});
            while (!Stack.IsEmpty())
            {
                const int32 At=Stack.Last().Node,To=Out(Nodes[At],Stack.Last().Next++);
                if (To!=INDEX_NONE)
                {
                    if (Order[To]==INDEX_NONE) { Order[To]=Low[To]=Time++; Open.Add(To); Stack.Add({To,0}); }
                    else if (Part[To]==INDEX_NONE) Low[At]=FMath::Min(Low[At],Order[To]);
                    continue;
                }
                if (Low[At]==Order[At])
                {
                    int32 Member;
                    do { Member=Open.Last(); Open.Pop(); Part[Member]=Parts; } while (Member!=At);
                    ++Parts;
                }
                Stack.Pop();
                if (!Stack.IsEmpty()) Low[Stack.Last().Node]=FMath::Min(Low[Stack.Last().Node],Low[At]);
            }
        }
    }
    // Quake II's arenas are full of gaps and ledges that a walk stops at. Run
    // and jump from one part of the graph to another it doesn't lead back
    // from, nearest first, until there's nothing more to join.
    void ConnectJumps(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FBox>& Exclusions,
        const FQuakeBotGeneratedNav::FCancelRef& Cancel)
    {
        constexpr int32 MaxRuns=30000,MaxTries=48,MaxJumps=2; const double Began=FPlatformTime::Seconds();
        const FVector Mins(-16,-16,-24),Maxs(16,16,32);
        struct FPair { int32 From,To; double Distance; };
        int32 Runs=0,Added=0,Checked=0;
        // The way to the run-up is walked, not simulated: open, and with floor under all of it.
        auto StandsBehind=[&](const FVector& Node,const FVector& Behind,FVector& Out) {
            FQuakeCTraceResult Hit;
            if (!Trace.TraceWorldHull(Node,Behind,Mins,Maxs,Hit,Result.Error) || Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return false;
            const int32 Steps=FMath::CeilToInt(FVector::Dist2D(Node,Behind)/16.0);
            for (int32 I=0; I<=Steps; ++I)
            {
                const FVector P=Steps ? Node+(Behind-Node)*(double(I)/Steps) : Node;
                if (!Trace.TraceWorldHull(P,P-FVector(0,0,4),Mins,Maxs,Hit,Result.Error) || Hit.bStartSolid || Hit.Fraction>=1.f || Hit.PlaneNormal.Z<.7) return false;
            }
            Out=Hit.EndPosition; return true;
        };
        auto TryJump=[&](int32 From,int32 To,FQuakeBotGeneratedNav::FJump& Out) {
            const FVector Standing=Result.Nodes[From].Origin,Destination=Result.Nodes[To].Origin;
            const FVector Line=(Destination-Standing).GetSafeNormal2D(); const double Length=FVector::Dist2D(Standing,Destination);
            for (const double Back : {0.0,32.0,64.0,96.0})
            {
                FVector Runup;
                if (!StandsBehind(Standing,Standing-Line*Back,Runup)) break;
                // The last floor before the gap is where a long jump has to leave from.
                double Edge=0;
                for (double Along=8; Along<Length; Along+=8)
                {
                    const FVector P=Runup+Line*(Back+Along); FQuakeCTraceResult Hit;
                    if (!Trace.TraceWorldHull(P,P-FVector(0,0,4),Mins,Maxs,Hit,Result.Error) || Hit.bStartSolid || Hit.Fraction>=1.f) break;
                    Edge=Along;
                }
                for (const double Early : {4.0,12.0,24.0,40.0,64.0})
                {
                    const double Leave=Back+Edge-Early;
                    if (Leave<66.0) break;
                    // 270 a second up and a run along, against gravity's 800
                    const double Fall=270.0*270.0+1600.0*(Runup.Z-Destination.Z+8.0);
                    if (Fall<0 || Length+Back-Leave>FQuakeCUserMove::RunSpeed()*(270.0+FMath::Sqrt(Fall))/800.0+24.0) break;
                    const FVector Takeoff=Runup+Line*Leave; FBox Bounds(ForceInit); bool bValid=true;
                    // The follower jumps on the first frame past the take-off: try every place in a frame's travel.
                    for (const float Frame : {1.f/72.f,1.f/30.f})
                        for (double Phase=0.0; Phase<=320.0*Frame && bValid; Phase+=2.0)
                        {
                            bool bArrived=false,bLiquid=false; FBox Box(ForceInit); ++Runs;
                            if (Cancel->IsCanceled()) { Result.bCanceled=true; return false; }
                            if (!FQuakeBotWalkProbe::SimulateJump(Trace,Runup+Line*Phase,Takeoff,Destination,bArrived,Result.Error,&Box,&bLiquid,Frame)) return false;
                            if (!bArrived || bLiquid || !Box.IsValid) bValid=false; else Bounds+=Box;
                        }
                    if (!bValid) continue;
                    Bounds+=Runup+Mins; Bounds+=Runup+Maxs; Bounds+=Standing+Mins; Bounds+=Standing+Maxs;
                    Bounds+=Destination+Mins; Bounds+=Destination+Maxs;
                    for (const FBox& Box : Exclusions) if (Bounds.Intersect(Box)) { bValid=false; break; }
                    if (!bValid) continue;
                    Out.Target=To; Out.Runup=Runup; Out.Takeoff=Takeoff; Out.Bounds=Bounds; return true;
                }
            }
            return false;
        };
        TArray<int32> Part; int32 Parts=0; FindParts(Result.Nodes,Part,Parts);
        const TArray<int32> First=Part;	// what the tries are counted between
        TArray<FPair> Pairs;
        for (int32 From=0; From<Result.Nodes.Num(); ++From) for (int32 To=0; To<Result.Nodes.Num(); ++To)
        {
            const FVector Delta=Result.Nodes[To].Origin-Result.Nodes[From].Origin;
            if (Part[From]==Part[To] || Delta.Z>44 || Delta.Z< -512 || Delta.SizeSquared2D()<72.0*72.0 || Delta.SizeSquared2D()>352.0*352.0) continue;
            Pairs.Add({From,To,Delta.SizeSquared()});
        }
        Pairs.Sort([](const FPair& A,const FPair& B) { return A.Distance==B.Distance ? (A.From==B.From ? A.To<B.To : A.From<B.From) : A.Distance<B.Distance; });
        struct FTried { int32 Tries=0,Found=0; };
        TMap<uint64,FTried> Tried;
        for (const FPair& Pair : Pairs)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            if (Runs>=MaxRuns) break;
            if (Added>=Checked+8) { FindParts(Result.Nodes,Part,Parts); Checked=Added; }
            if (Part[Pair.From]==Part[Pair.To]) continue;	// jumps there and back have joined them
            FTried& Between=Tried.FindOrAdd((uint64(uint32(First[Pair.From]))<<32)|uint32(First[Pair.To]));
            auto& Node=Result.Nodes[Pair.From];
            if (Between.Tries>=MaxTries || Between.Found>=MaxJumps || Node.Links.Contains(Pair.To) || Node.TeleportLinks.Contains(Pair.To) ||
                Node.PlatformLinks.ContainsByPredicate([&](const auto& Link) { return Link.Target==Pair.To; })) continue;
            FQuakeBotGeneratedNav::FJump Jump; const int32 Before=Runs;
            const bool bFound=TryJump(Pair.From,Pair.To,Jump);
            if (Result.bCanceled || !Result.Error.IsEmpty()) return;
            if (Runs>Before) ++Between.Tries;
            if (bFound) { Node.Jumps.Add(Jump); ++Between.Found; ++Added; }
        }
        // A jump to where nothing leads on strands the bot, and taking one away may leave another so.
        for (int32 Dropped=1; Dropped>0;)
        {
            Dropped=0;
            for (auto& Node : Result.Nodes)
                Dropped+=Node.Jumps.RemoveAll([&](const auto& Jump) {
                    const auto& Landing=Result.Nodes[Jump.Target];
                    return Landing.Links.IsEmpty() && Landing.TeleportLinks.IsEmpty() && Landing.PlatformLinks.IsEmpty() && Landing.Jumps.IsEmpty();
                });
            Added-=Dropped;
        }
        UE_LOG(LogTemp,Display,TEXT("Generated jumps: %d, leaving %d parts, %d runs of %d pairs in %.1f seconds"),Added,Parts,Runs,Pairs.Num(),FPlatformTime::Seconds()-Began);
    }
    // Quake II's players double jump to ledges no other jump reaches. Off any
    // step beside a node, to floors over it that there's no walking to, or only
    // a long way round.
    void ConnectDoubleJumps(FResult& Result,const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FBox>& Exclusions,
        const FQuakeBotGeneratedNav::FCancelRef& Cancel)
    {
        constexpr int32 MaxRuns=20000,MaxTries=24,MaxTo=2; const double Began=FPlatformTime::Seconds();
        constexpr double Far=1200.0;
        const FVector Mins(-16,-16,-24),Maxs(16,16,32);
        struct FPair { int32 From,To; FVector Edge,Way; double Rise,Distance; bool bOnly; };
        int32 Runs=0,Added=0;
        FQuakeBotDoubleJump::FWorld World;
        World.Sweep=[&](const FVector& A,const FVector& B,const FVector& Lower,const FVector& Upper,FQuakeBotDoubleJump::FHit& Out) {
            FQuakeCTraceResult Hit;
            if (!Trace.TraceWorldHull(A,B,Lower,Upper,Hit,Result.Error)) return false;
            Out.Fraction=Hit.Fraction; Out.bStartSolid=Hit.bStartSolid; Out.bAllSolid=Hit.bAllSolid; Out.End=Hit.EndPosition; Out.Normal=Hit.PlaneNormal;
            return true;
        };
        World.Open=[&](const FVector& Point,bool& bEmpty) {
            int32 Contents=0; if (!Trace.PointContents(Point,Contents,Result.Error)) return false;
            bEmpty=Contents==-1; return true;
        };
        // Walked straight there, over floor all the way.
        auto Stands=[&](const FVector& Node,const FVector& Behind,FVector& Out) {
            FQuakeCTraceResult Hit;
            if (!Trace.TraceWorldHull(Node,Behind,Mins,Maxs,Hit,Result.Error) || Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return false;
            const int32 Steps=FMath::Max(1,FMath::CeilToInt(FVector::Dist2D(Node,Behind)/16.0));
            for (int32 I=0; I<=Steps; ++I)
            {
                const FVector P=Node+(Behind-Node)*(double(I)/Steps);
                if (!Trace.TraceWorldHull(P,P-FVector(0,0,4),Mins,Maxs,Hit,Result.Error) || Hit.bStartSolid || Hit.Fraction>=1.f || Hit.PlaneNormal.Z<.7) return false;
            }
            Out=Hit.EndPosition; return true;
        };
        // How far each node is from one as the graph stands, up to Far.
        TArray<double> Away; Away.Init(Far,Result.Nodes.Num()); TArray<int32> Reached;
        auto Measure=[&](int32 From) {
            using FStep=std::pair<double,int32>;
            std::priority_queue<FStep,std::vector<FStep>,std::greater<FStep>> Open;
            for (int32 Node : Reached) Away[Node]=Far;
            Reached.Reset(); Away[From]=0; Reached.Add(From); Open.push({0.0,From});
            while (!Open.empty())
            {
                const auto [Cost,At]=Open.top(); Open.pop();
                if (Cost>Away[At]) continue;
                const auto& Node=Result.Nodes[At];
                auto Go=[&](int32 To,double More) {
                    if (Cost+More>=Away[To]) return;
                    if (Away[To]==Far) Reached.Add(To);
                    Away[To]=Cost+More; Open.push({Cost+More,To});
                };
                for (int32 To : Node.Links) Go(To,FVector::Dist(Node.Origin,Result.Nodes[To].Origin));
                for (int32 To : Node.TeleportLinks) Go(To,100.0);
                for (const auto& Lift : Node.PlatformLinks) Go(Lift.Target,FVector::Dist(Node.Origin,Result.Nodes[Lift.Target].Origin)+300.0);
                for (const auto& Jump : Node.Jumps) Go(Jump.Target,FVector::Dist(Node.Origin,Result.Nodes[Jump.Target].Origin)+100.0);
            }
        };
        TArray<FPair> Pairs;
        for (int32 From=0; From<Result.Nodes.Num(); ++From)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            const FVector At=Result.Nodes[From].Origin; bool bMeasured=false;
            if (Result.Nodes[From].Links.IsEmpty()) continue;
            for (int32 Turn=0; Turn<16; ++Turn)
            {
                const double Angle=Turn*UE_PI/8.0; const FVector Way(FMath::Cos(Angle),FMath::Sin(Angle),0);
                FVector Edge=FVector::ZeroVector; double Rise=0.0;
                for (double Along=40.0; Along<=168.0; Along+=8.0)
                {
                    const FVector P=At+Way*Along; FQuakeCTraceResult Hit;
                    if (!Trace.TraceWorldHull(P+FVector(0,0,64),P-FVector(0,0,4),Mins,Maxs,Hit,Result.Error)) return;
                    if (Hit.bStartSolid || Hit.bAllSolid) break;
                    if (Hit.Fraction>=1.f) continue;	// a gap
                    if (Hit.EndPosition.Z-At.Z<20.0) continue;
                    if (Hit.PlaneNormal.Z>=.7) { Edge=FVector(P.X,P.Y,Hit.EndPosition.Z); Rise=Hit.EndPosition.Z-At.Z; }
                    break;
                }
                if (Rise<=0.0) continue;
                for (int32 To=0; To<Result.Nodes.Num(); ++To)
                {
                    const FVector Up=Result.Nodes[To].Origin-Edge,Delta=Result.Nodes[To].Origin-At;
                    if (Delta.Z<=44.0 || Up.Z>144.0 || Up.SizeSquared2D()>224.0*224.0 || Up.X*Way.X+Up.Y*Way.Y<.6*Up.Size2D()-24.0 ||
                        Result.Nodes[To].Links.IsEmpty()) continue;
                    if (!bMeasured) { Measure(From); bMeasured=true; }
                    if (Away[To]<FVector::Dist(At,Result.Nodes[To].Origin)*2.0+384.0) continue;
                    Pairs.Add({From,To,Edge,Way,Rise,Delta.SizeSquared(),Away[To]>=Far});
                }
            }
        }
        Pairs.Sort([](const FPair& A,const FPair& B) {
            return A.bOnly!=B.bOnly ? A.bOnly : A.Distance!=B.Distance ? A.Distance<B.Distance : A.From!=B.From ? A.From<B.From : A.To<B.To; });
        TMap<int32,int32> Tried,Found;
        for (const FPair& Pair : Pairs)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return; }
            if (Runs>=MaxRuns) break;
            auto& Node=Result.Nodes[Pair.From];
            if (Tried.FindOrAdd(Pair.To)>=MaxTries || Found.FindOrAdd(Pair.To)>=MaxTo || Node.Links.Contains(Pair.To) || Node.TeleportLinks.Contains(Pair.To) ||
                Node.PlatformLinks.ContainsByPredicate([&](const auto& Link) { return Link.Target==Pair.To; }) ||
                Node.Jumps.ContainsByPredicate([&](const auto& Link) { return Link.Target==Pair.To; })) continue;
            ++Tried[Pair.To]; bool bFound=false;
            for (const double Back : {0.0,40.0,80.0})
            {
                FQuakeBotDoubleJump::FPlan Plan;
                if (bFound || !Stands(Node.Origin,Node.Origin-Pair.Way*Back,Plan.Runup)) break;
                const double Reach=FVector::Dist2D(Plan.Runup,Pair.Edge);
                Plan.Step=Pair.Edge+Pair.Way*16.0; Plan.End=Result.Nodes[Pair.To].Origin;
                for (double Early=20.0; Early<=100.0 && Reach-Early>=48.0 && !bFound; Early+=10.0)
                {
                    FBox Bounds(ForceInit); Plan.Takeoff=Plan.Runup+Pair.Way*(Reach-Early);
                    if (!FQuakeBotDoubleJump::Check(World,Plan,bFound,Bounds,Runs)) return;
                    if (!bFound) continue;
                    for (const FVector& Point : {Plan.Runup,Node.Origin,Plan.End}) { Bounds+=Point+Mins; Bounds+=Point+Maxs; }
                    for (const FBox& Box : Exclusions) if (Bounds.Intersect(Box)) { bFound=false; break; }
                    if (!bFound) continue;
                    FQuakeBotGeneratedNav::FJump Jump; Jump.Target=Pair.To; Jump.Runup=Plan.Runup; Jump.Takeoff=Plan.Takeoff;
                    Jump.Bounds=Bounds; Jump.bDouble=true; Jump.Step=Plan.Step;
                    Node.Jumps.Add(Jump); ++Found[Pair.To]; ++Added;
                }
            }
        }
        UE_LOG(LogTemp,Display,TEXT("Generated double jumps: %d, %d runs of %d pairs in %.1f seconds"),Added,Runs,Pairs.Num(),FPlatformTime::Seconds()-Began);
    }
    FResult Build(const FQuakeCHullTrace::FStaticSnapshot& Trace,const TArray<FVector>& Seeds,const TArray<FBox>& Exclusions,
        int32 MaxNodes,const FQuakeBotGeneratedNav::FCancelRef& Cancel,
        const TArray<FQuakeBotGeneratedNav::FTeleportTrigger>& Triggers,const TArray<FQuakeBotGeneratedNav::FTeleportDestination>& Destinations,
        const TArray<FQuakeBotGeneratedNav::FPlatform>& Platforms,const TArray<FQuakeCHullTrace::FCapturedMapBrush>& Supports,
        const TArray<FQuakeBotGeneratedNav::FPad>& Pads)
    {
        FResult Result;
        if (MaxNodes<1 || MaxNodes>4096 || Seeds.Num()>4096 || Exclusions.Num()>65536 || Triggers.Num()>65536 || Destinations.Num()>4096 || Supports.Num()>128)
        { Result.Error=TEXT("Invalid generated navigation bounds"); return Result; }
        for (const FBox& Box : Exclusions) if (!Box.IsValid || Box.Min.ContainsNaN() || Box.Max.ContainsNaN() ||
            Box.Min.GetAbsMax()>1000000.0 || Box.Max.GetAbsMax()>1000000.0 ||
            Box.Min.X>Box.Max.X || Box.Min.Y>Box.Max.Y || Box.Min.Z>Box.Max.Z)
        { Result.Error=TEXT("Invalid generated navigation exclusion bounds"); return Result; }
        for (const auto& Trigger : Triggers) if (!Trigger.Bounds.IsValid || Trigger.Bounds.Min.ContainsNaN() || Trigger.Bounds.Max.ContainsNaN() ||
            Trigger.Bounds.Min.GetAbsMax()>1000000.0 || Trigger.Bounds.Max.GetAbsMax()>1000000.0 ||
            Trigger.Bounds.Min.X>Trigger.Bounds.Max.X || Trigger.Bounds.Min.Y>Trigger.Bounds.Max.Y || Trigger.Bounds.Min.Z>Trigger.Bounds.Max.Z)
        { Result.Error=TEXT("Invalid generated teleport bounds"); return Result; }
        for (const auto& Destination : Destinations) if (Destination.Origin.ContainsNaN() || Destination.Origin.GetAbsMax()>1000000.0)
        { Result.Error=TEXT("Invalid generated teleport destination"); return Result; }
        TSet<int32> SupportEntities;
        for (const auto& Brush : Supports)
        {
            if (Brush.Entity<=0 || Brush.Generation==0 || Brush.ModelIndex<=0 || SupportEntities.Contains(Brush.Entity) ||
                Brush.Origin.ContainsNaN() || Brush.Origin.GetAbsMax()>1000000.0 || !Brush.Bounds.IsValid ||
                Brush.Bounds.Min.ContainsNaN() || Brush.Bounds.Max.ContainsNaN() ||
                Brush.Bounds.Min.GetAbsMax()>1000000.0 || Brush.Bounds.Max.GetAbsMax()>1000000.0 ||
                Brush.Bounds.Min.X>Brush.Bounds.Max.X || Brush.Bounds.Min.Y>Brush.Bounds.Max.Y || Brush.Bounds.Min.Z>Brush.Bounds.Max.Z)
            { Result.Error=TEXT("Invalid generated stationary support"); return Result; }
            SupportEntities.Add(Brush.Entity);
        }
        bool bAllowWater=true;
#if WITH_DEV_AUTOMATION_TESTS
        bAllowWater=!FParse::Param(FCommandLine::Get(),TEXT("QuakeGeneratedNoWater"));
#endif
        TMap<FIntVector,int32> Indices;
        auto Insert=[&](const FVector& Position) -> int32 {
            const FIntVector K=Key(Position);
            if (const int32* Existing=Indices.Find(K)) return *Existing;
            if (Result.Nodes.Num()>=MaxNodes) { Result.bLimited=true; return INDEX_NONE; }
            const int32 Index=Result.Nodes.Add({Position,{}}); Indices.Add(K,Index); return Index;
        };
        TArray<FVector> Starts=Seeds;
        // As for the depth below: Quake's own maps keep the graph they have.
        if (Trace.IsAnotherGames())
        {
            for (const auto& Pad : Pads)
                if (!Pad.Bounds.IsValid || Pad.Bounds.Min.ContainsNaN() || Pad.Bounds.Max.ContainsNaN() || Pad.Bounds.Min.GetAbsMax()>1000000.0 ||
                    Pad.Bounds.Max.GetAbsMax()>1000000.0 || Pad.Velocity.ContainsNaN() || Pad.Velocity.GetAbsMax()>1000000.0 ||
                    !(Pad.Gravity>1.0 && Pad.Gravity<100000.0) || Pads.Num()>256)
                { Result.Error=TEXT("Invalid generated jump pad"); return Result; }
            Result.Pads=Pads;
            if (!PreparePads(Trace,Exclusions,Result,Starts)) return Result;
        }
        for (const FVector& Seed : Starts)
        {
            if (Cancel->IsCanceled()) { Result.bCanceled=true; return Result; }
            if (Seed.ContainsNaN() || Seed.GetAbsMax()>1000000.0) { Result.Error=TEXT("Invalid generated navigation seed"); return Result; }
            const FVector Grid(FMath::RoundToInt(Seed.X/64.0)*64.0,FMath::RoundToInt(Seed.Y/64.0)*64.0,Seed.Z);
            // A rounded cell can land in a trigger, mover, or wall even when
            // nearby floor is usable. Try neighboring cells only if that first
            // choice fails; each seed still contributes at most one node.
            TArray<FVector> Candidates;
            Candidates.Add(Grid);
            for (int32 X=-1; X<=1; ++X) for (int32 Y=-1; Y<=1; ++Y)
                if (X!=0 || Y!=0) Candidates.Add(Grid+FVector(X*64.0,Y*64.0,0));
            Candidates.Sort([&Seed](const FVector& A,const FVector& B) { return FVector::DistSquared2D(A,Seed)<FVector::DistSquared2D(B,Seed); });
            bool bSeeded=false;
            for (const FVector& Candidate : Candidates)
            {
                if (Cancel->IsCanceled()) { Result.bCanceled=true; return Result; }
                FVector Floor; FString ProbeError;
                if (!FindFloor(Trace,Candidate,Floor,ProbeError,bAllowWater)) { if (!ProbeError.IsEmpty()) { Result.Error=ProbeError; return Result; } continue; }
                if (NearExclusion(Floor,Floor,Exclusions)) continue;
                Insert(Floor);
                bSeeded=true;
                if (!Candidate.Equals(Grid)) ++Result.Stats.SeedFallbacks;
                break;
            }
            // A narrow passage may miss every grid point. Try its actual map
            // seed as a final fallback, retaining the usual floor and entity
            // exclusions before allowing the flood to expand from it.
            if (!bSeeded && !Result.bLimited)
            {
                FVector Floor; FString ProbeError;
                if (FindFloor(Trace,Seed,Floor,ProbeError,bAllowWater))
                {
                    if (!NearExclusion(Floor,Floor,Exclusions) && !Indices.Contains(Key(Floor)))
                    { Insert(Floor); ++Result.Stats.ExactSeedFallbacks; }
                }
                else if (!ProbeError.IsEmpty()) { Result.Error=ProbeError; return Result; }
            }
            if (Result.bLimited) break;
        }
        // Quake's maps keep what bots have learned of them: a graph made another
        // way would forget it. No fall hurts Quake's player by more than five.
        const double Depth=Trace.IsAnotherGames() ? 512 : 128;
        const FVector Directions[4]={FVector(64,0,0),FVector(-64,0,0),FVector(0,64,0),FVector(0,-64,0)};
        for (int32 Index=0; Index<Result.Nodes.Num(); ++Index)
        {
            const FVector Start=Result.Nodes[Index].Origin;
            for (const FVector& Direction : Directions)
            {
                if (Cancel->IsCanceled()) { Result.bCanceled=true; return Result; }
                FVector End; FString ProbeError;
                if (!FindFloor(Trace,Start+Direction,End,ProbeError,bAllowWater,Depth)) { if (!ProbeError.IsEmpty()) { Result.Error=ProbeError; return Result; } ++Result.Stats.FloorMisses; continue; }
                const double Height=End.Z-Start.Z;
                if (Height>48 || Height< -Depth) { ++Result.Stats.HeightRejects; continue; }
                if (NearExclusion(Start,End,Exclusions)) { ++Result.Stats.ExclusionRejects; continue; }
                const int32* Existing=Indices.Find(Key(End));
                if (!Existing && Result.Nodes.Num()>=MaxNodes) { Result.bLimited=true; continue; }
                // A quantized key may represent a slightly different floor.
                // Never validate against one endpoint and link to another.
                if (Existing)
                {
                    const FVector Actual=Result.Nodes[*Existing].Origin;
                    if (FVector::DistSquared(Actual,End)>1.0)
                    {
                        // Different seed alignments can meet in one grid cell.
                        // Only bridge a nearly level, directly clear path and
                        // simulate to the actual existing node below.
                        if (FMath::Abs(Actual.Z-Start.Z)>2 || NearExclusion(Start,Actual,Exclusions))
                        { ++Result.Stats.KeyMismatches; continue; }
                        FQuakeCTraceResult Hit;
                        if (!Trace.TraceWorldHull(Start,Actual,FVector(-16,-16,-24),FVector(16,16,32),Hit,ProbeError))
                        { Result.Error=ProbeError; return Result; }
                        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) { ++Result.Stats.KeyMismatches; continue; }
                    }
                    End=Actual;
                }
                bool bArrived=false,bLiquid=false; FBox WalkBounds(ForceInit);
                if (!FQuakeBotWalkProbe::Simulate(Trace,Start,End,bArrived,ProbeError,&bLiquid,&WalkBounds)) { Result.Error=ProbeError; return Result; }
                if (bLiquid)
                {
                    if (!bAllowWater) { ++Result.Stats.LiquidRejects; continue; }
                    bool bSawWater=false;
                    if (!FQuakeBotWalkProbe::SimulateSwim(Trace,Start,End,bArrived,bSawWater,WalkBounds,ProbeError))
                    { Result.Error=ProbeError; return Result; }
                    if (!bSawWater) { ++Result.Stats.LiquidRejects; continue; }
                }
                if (!bArrived) { ++Result.Stats.SimulationRejects; continue; }
                FBox SafeBounds(WalkBounds.Min+FVector(-8,-8,-8),WalkBounds.Max+FVector(8,8,0));
                bool bExcluded=false;
                for (const FBox& Box : Exclusions) if (SafeBounds.Intersect(Box)) { bExcluded=true; break; }
                if (bExcluded) { ++Result.Stats.ExclusionRejects; continue; }
                const int32 Target=Insert(End);
                if (Target!=INDEX_NONE && Target!=Index && !Result.Nodes[Index].Links.Contains(Target))
                { Result.Nodes[Index].Links.Add(Target); Result.Nodes[Index].LinkBounds.Add(SafeBounds); }
            }
            if (bAllowWater && !ConnectWaterExits(Result,Trace,Exclusions,Index,Directions,Indices,Insert)) return Result;
        }
        ConnectConditionalWalks(Result,Trace,Exclusions,Cancel);
        if (!Result.bCanceled && Result.Error.IsEmpty()) ConnectTeleports(Result,Trace,Exclusions,Triggers,Destinations,Cancel,bAllowWater);
        if (!Result.bCanceled && Result.Error.IsEmpty() && !Result.Pads.IsEmpty()) ConnectPads(Result,Trace,Exclusions,Cancel);
        if (!Result.bCanceled && Result.Error.IsEmpty()) ConnectPlatforms(Result,Trace,Exclusions,Platforms,Cancel);
        if (!Result.bCanceled && Result.Error.IsEmpty() && !Supports.IsEmpty()) ConnectSupports(Result,Trace,Seeds,Exclusions,Supports,MaxNodes,Cancel);
        if (!Result.bCanceled && Result.Error.IsEmpty() && Trace.IsAnotherGames()) ConnectJumps(Result,Trace,Exclusions,Cancel);
        if (!Result.bCanceled && Result.Error.IsEmpty() && FQuakeCUserMove::GetGame()==2) ConnectDoubleJumps(Result,Trace,Exclusions,Cancel);
        return Result;
    }
}

bool FQuakeBotGeneratedNav::CapturePlatforms(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,TArray<FPlatform>& Out,FString& Error)
{
    Error.Reset(); TArray<FPlatform> Platforms; TArray<FQuakeCHullTrace::FCapturedMapBrush> Brushes;
    if (!Trace.CaptureMapBrushes(Brushes,Error)) return false;
    const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    FQuakeCDefinition Class,Pos1,Pos2,Solid,Enemy,Touch,Min,Max;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("pos1"),Pos1) ||
        !Program.FindField(TEXT("pos2"),Pos2) || !Program.FindField(TEXT("solid"),Solid) ||
        !Program.FindField(TEXT("enemy"),Enemy) || !Program.FindField(TEXT("touch"),Touch) ||
        !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max))
    { Out=MoveTemp(Platforms); return true; }
    auto Vector=[&](int32 Entity,const FQuakeCDefinition& Field,FVector& Value) {
        uint32 W[3]; float V[3]; if (!Host.ReadEntityField(Entity,Field.Offset,3,W,Error)) return false;
        FMemory::Memcpy(V,W,sizeof(V)); Value=FVector(V[0],V[1],V[2]);
        return !Value.ContainsNaN() && Value.GetAbsMax()<=1000000.0;
    };
    for (const auto& Brush : Brushes)
    {
        uint32 NameWord=0;
        if (!Host.ReadEntityField(Brush.Entity,Class.Offset,1,&NameWord,Error) || NameWord>MAX_int32) return false;
        if (!QuakeBotDevices::IsPlat(Server.GetRuntime().GetString(static_cast<int32>(NameWord)))) continue;
        FPlatform Platform; Platform.Brush=Brush;
        if (!Vector(Brush.Entity,Pos1,Platform.TopOrigin) || !Vector(Brush.Entity,Pos2,Platform.BottomOrigin))
        { if (Error.IsEmpty()) Error=TEXT("Invalid platform endpoints"); return false; }
        const FVector Travel=Platform.TopOrigin-Platform.BottomOrigin;
        if (FMath::Abs(Travel.X)>.01 || FMath::Abs(Travel.Y)>.01 || Travel.Z<=0 || Travel.Z>MaxPlatformTravel ||
            FMath::Abs(Brush.Origin.X-Platform.BottomOrigin.X)>.01 || FMath::Abs(Brush.Origin.Y-Platform.BottomOrigin.Y)>.01 ||
            Brush.Origin.Z<Platform.BottomOrigin.Z-1 || Brush.Origin.Z>Platform.TopOrigin.Z+1) continue;
        int32 Matches=0;
        for (int32 E=Server.GetMaxClients()+1; E<Host.GetEntityCount(); ++E)
        {
            if (!Host.IsAlive(E)) continue;
            uint32 SolidWord=0,EnemyWord=0,TouchWord=0; float Solidity=0;
            if (!Host.ReadEntityField(E,Solid.Offset,1,&SolidWord,Error) || !Host.ReadEntityField(E,Enemy.Offset,1,&EnemyWord,Error) ||
                !Host.ReadEntityField(E,Touch.Offset,1,&TouchWord,Error)) return false;
            FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity));
            if (Solidity!=1.f || EnemyWord!=static_cast<uint32>(Brush.Entity) || TouchWord==0) continue;
            FVector A,B; if (!Vector(E,Min,A) || !Vector(E,Max,B) || A.X>B.X || A.Y>B.Y || A.Z>B.Z)
            { if (Error.IsEmpty()) Error=TEXT("Invalid platform trigger bounds"); return false; }
            ++Matches; Platform.Trigger=E; Platform.TriggerGeneration=Host.GetEntityGeneration(E); Platform.TriggerBounds=FBox(A,B);
        }
        if (Matches==1) Platforms.Add(MoveTemp(Platform));
    }
    Out=MoveTemp(Platforms); return true;
}

bool FQuakeBotGeneratedNav::CaptureInputs(FQuakeCServer& Server,FInputs& Out,FString& Error)
{
    Error.Reset(); FInputs Inputs; auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram();
    TArray<FBox> UnsafeTriggers;
    if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,UnsafeTriggers,Error)) return false;
    FQuakeCDefinition Class,Origin,Min,Max,Solid,Touch,Target,TargetName;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("origin"),Origin) ||
        !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max) || !Program.FindField(TEXT("solid"),Solid) ||
        !Program.FindField(TEXT("touch"),Touch))
    { Error=TEXT("Generated navigation requires entity positions and bounds"); return false; }
    const bool bTeleportFields=Program.FindField(TEXT("target"),Target) && Program.FindField(TEXT("targetname"),TargetName);
    auto Text=[&](int32 Entity,const FQuakeCDefinition& Field,FString& Value) {
        uint32 W=0; if (!Host.ReadEntityField(Entity,Field.Offset,1,&W,Error) || W>MAX_int32) return false;
        Value=Server.GetRuntime().GetString(static_cast<int32>(W)); return true;
    };
    auto Vector=[&](int32 Entity,const FQuakeCDefinition& Field,FVector& Value) {
        uint32 W[3]; float V[3]; if (!Host.ReadEntityField(Entity,Field.Offset,3,W,Error)) return false;
        FMemory::Memcpy(V,W,sizeof(V)); Value=FVector(V[0],V[1],V[2]);
        if (Value.ContainsNaN() || Value.GetAbsMax()>1000000.0) { Error=TEXT("Invalid generated navigation entity position"); return false; }
        return true;
    };
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 NameWord=0,SolidWord=0,TouchWord=0; float Solidity=0;
        if (!Host.ReadEntityField(Entity,Class.Offset,1,&NameWord,Error) ||
            !Host.ReadEntityField(Entity,Solid.Offset,1,&SolidWord,Error) || !Host.ReadEntityField(Entity,Touch.Offset,1,&TouchWord,Error)) return false;
        if (NameWord>MAX_int32) { Error=TEXT("Invalid generated navigation entity class"); return false; }
        FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity));
        if (!FMath::IsFinite(Solidity)) { Error=TEXT("Invalid generated navigation entity solidity"); return false; }
        const FString Name=Server.GetRuntime().GetString(static_cast<int32>(NameWord));
        const bool bPickup=FQuakeBotPickups::IsPickup(Name);
        if (bPickup || Name==TEXT("info_player_deathmatch") || Name==TEXT("info_player_start") || Name==TEXT("info_teleport_destination"))
        {
            FVector Position; if (!Vector(Entity,Origin,Position)) return false;
            if (Inputs.Seeds.Num()>=4096) { Error=TEXT("Too many generated navigation seeds"); return false; }
            Inputs.Seeds.Add(Position);
            if (bTeleportFields && Name==TEXT("info_teleport_destination"))
            {
                FString TargetValue; if (!Text(Entity,TargetName,TargetValue)) return false;
                if (!TargetValue.IsEmpty()) Inputs.TeleportDestinations.Add({MoveTemp(TargetValue),Position});
            }
        }
        if ((Solidity==1.f && TouchWord!=0 && !bPickup) || Solidity==4.f)
        {
            FVector A,B; if (!Vector(Entity,Min,A) || !Vector(Entity,Max,B)) return false;
            if (A.X>B.X || A.Y>B.Y || A.Z>B.Z || Inputs.ExclusionBounds.Num()>=65536)
            { Error=TEXT("Invalid generated navigation entity bounds"); return false; }
            // Reuse the live trigger classifier: verified inert path corners
            // need not split the worker graph. Generated links still check
            // current trigger state when planned; walks also recheck in motion.
            if (Solidity==1.f && !UnsafeTriggers.ContainsByPredicate([&](const FBox& Box) {
                return Box.Min.Equals(A,.01) && Box.Max.Equals(B,.01);
            })) continue;
            Inputs.ExclusionBounds.Add(FBox(A,B));
            if (bTeleportFields && Name==TEXT("trigger_teleport") && Solidity==1.f)
            {
                FString TargetValue; if (!Text(Entity,Target,TargetValue)) return false;
                if (!TargetValue.IsEmpty()) Inputs.Teleports.Add({MoveTemp(TargetValue),FBox(A,B)});
            }
            bool bPad=false; FPad Pad;
            if (Solidity==1.f && !ReadPad(Server,Entity,Pad,bPad,Error)) return false;
            if (bPad && Inputs.Pads.Num()<256) Inputs.Pads.Add(Pad);
        }
    }
    Out=MoveTemp(Inputs); return true;
}

bool FQuakeBotGeneratedNav::ReadPad(FQuakeCServer& Server,int32 Entity,FPad& Out,bool& bPad,FString& Error)
{
    bPad=false; Out=FPad(); const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    FQuakeCDefinition Class,Touch,Fields[6]; uint32 Name=0,Callback=0,Words[12]; float V[12]; int32 Count=0;
    // Any other touch may throw a player some other way.
    const int32 Push=Program.FindFunction(TEXT("trigger_push_touch"));
    if (Push<=0 || !Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("touch"),Touch)) return true;
    if (!Host.ReadEntityField(Entity,Class.Offset,1,&Name,Error) || !Host.ReadEntityField(Entity,Touch.Offset,1,&Callback,Error)) return false;
    if (Callback!=static_cast<uint32>(Push) || Name>MAX_int32 || Server.GetRuntime().GetString(static_cast<int32>(Name))!=TEXT("trigger_push")) return true;
    const TPair<const TCHAR*,int32> Wanted[]={{TEXT("solid"),1},{TEXT("speed"),1},{TEXT("spawnflags"),1},{TEXT("movedir"),3},
        {TEXT("absmin"),3},{TEXT("absmax"),3}};
    for (int32 I=0; I<6; ++I)
    {
        if (!Program.FindField(Wanted[I].Key,Fields[I])) return true;
        if (!Host.ReadEntityField(Entity,Fields[I].Offset,Wanted[I].Value,Words+Count,Error)) return false;
        Count+=Wanted[I].Value;
    }
    FMemory::Memcpy(V,Words,sizeof(V));
    for (float Value : V) if (!FMath::IsFinite(Value) || FMath::Abs(Value)>1000000.f) return true;
    Out.Velocity=FVector(V[3],V[4],V[5])*(V[1]*10.0); Out.Bounds=FBox(FVector(V[6],V[7],V[8]),FVector(V[9],V[10],V[11]));
    Out.bFlight=BotSV_PadFlight(FQuakeCUserMove::GetGame())!=0;
    Out.Gravity=FQuakeCvars::Get().GetFloat(TEXT("sv_gravity"),800.f);
    // PUSH_ONCE goes when it's used.
    bPad=V[0]==1.f && V[2]>=0.f && V[2]<16777216.f && (static_cast<int32>(V[2])&1)==0 && Out.Gravity>1.0 && Out.Gravity<100000.0 &&
        Out.Velocity.Z>0.0 && Out.Velocity.GetAbsMax()<=100000.0;
    return true;
}

FVector FQuakeBotGeneratedNav::SteerFall(const FVector& Origin,const FVector& Velocity,const FVector& Landing,double Gravity,bool bFlight)
{ return QuakeBotSteerFall(Origin,Velocity,Landing,Gravity,bFlight); }

bool FQuakeBotGeneratedNav::CaptureSupports(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
    TArray<FQuakeCHullTrace::FCapturedMapBrush>& Out,FString& Error)
{
    Out.Reset(); Error.Reset(); TArray<FQuakeCHullTrace::FCapturedMapBrush> Brushes;
    if (!Trace.IsOwnedBy(Server)) { Error=TEXT("Stationary support capture requires the owning server"); return false; }
    if (!Trace.CaptureMapBrushes(Brushes,Error)) return false;
    for (const auto& Brush : Brushes)
    {
        bool Inert=false; if (!IsInertSupport(Server,Brush,Inert,Error)) return false;
        if (Inert) { Out.Add(Brush); if (Out.Num()>=128) break; }
    }
    return true;
}

bool FQuakeBotGeneratedNav::IsSupportCurrent(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,
    const FQuakeCHullTrace::FCapturedMapBrush& Support,bool& bCurrent,FString& Error)
{
    bCurrent=false; Error.Reset(); bool Inert=false;
    if (!Trace.IsOwnedBy(Server)) { Error=TEXT("Stationary support validation requires the owning server"); return false; }
    if (!IsInertSupport(Server,Support,Inert,Error)) return false;
    if (!Inert) return true;
    TArray<FQuakeCHullTrace::FCapturedMapBrush> Brushes;
    if (!Trace.CaptureMapBrushes(Brushes,Error)) return false;
    bCurrent=Brushes.ContainsByPredicate([&](const auto& Brush) {
        return Brush.Entity==Support.Entity && Brush.Generation==Support.Generation && Brush.ModelIndex==Support.ModelIndex &&
            Brush.Origin.Equals(Support.Origin,.01) && Brush.Bounds.Min.Equals(Support.Bounds.Min,.01) && Brush.Bounds.Max.Equals(Support.Bounds.Max,.01);
    });
    return true;
}

int32 FQuakeBotGeneratedNav::AddPlatformSeeds(TConstArrayView<FPlatform> Platforms,FInputs& Inputs)
{
    const int32 Initial=Inputs.Seeds.Num();
    for (const FPlatform& Platform : Platforms)
    {
        const FBox& Bounds=Platform.Brush.Bounds;
        if (!Bounds.IsValid || Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN() ||
            Platform.Brush.Origin.ContainsNaN() || Platform.BottomOrigin.ContainsNaN() || Platform.TopOrigin.ContainsNaN()) continue;
        const FVector Center=Bounds.GetCenter(),Extent=Bounds.GetExtent();
        if (Extent.X<0 || Extent.Y<0 || Extent.Z<0 || Extent.GetAbsMax()>100000.0) continue;
        const FVector Offsets[4]={FVector(Extent.X+64,0,0),FVector(-Extent.X-64,0,0),
            FVector(0,Extent.Y+64,0),FVector(0,-Extent.Y-64,0)};
        for (const FVector& Pose : {Platform.BottomOrigin,Platform.TopOrigin})
            for (const FVector& Offset : Offsets)
            {
                if (Inputs.Seeds.Num()>=4096) return Inputs.Seeds.Num()-Initial;
                const FVector Shift=Pose-Platform.Brush.Origin;
                const FVector Seed(Center.X+Shift.X+Offset.X,Center.Y+Shift.Y+Offset.Y,Bounds.Max.Z+Shift.Z+23.0);
                if (!Seed.ContainsNaN() && Seed.GetAbsMax()<=1000000.0) Inputs.Seeds.Add(Seed);
            }
    }
    return Inputs.Seeds.Num()-Initial;
}

UE::Tasks::TTask<FQuakeBotGeneratedNav::FResult> FQuakeBotGeneratedNav::Begin(
    TUniquePtr<const FQuakeCHullTrace::FStaticSnapshot> Snapshot,
    TArray<FVector> Seeds,TArray<FBox> ExclusionBounds,int32 MaxNodes,FCancelRef Cancel,
    TArray<FTeleportTrigger> Teleports,TArray<FTeleportDestination> Destinations,TArray<FPlatform> Platforms,
    TArray<FQuakeCHullTrace::FCapturedMapBrush> Supports,TArray<FPad> Pads)
{
    return UE::Tasks::Launch(TEXT("QuakeBotGenerateNavigation"),[Trace=MoveTemp(Snapshot),Inputs=MoveTemp(Seeds),Exclusions=MoveTemp(ExclusionBounds),
        Triggers=MoveTemp(Teleports),Destinations=MoveTemp(Destinations),Platforms=MoveTemp(Platforms),Supports=MoveTemp(Supports),Pads=MoveTemp(Pads),MaxNodes,Cancel,Player=FQuakeCUserMove::GetGame()] {
        const FQuakeCUserMove::FPlaying Playing(Player);
        if (Cancel->IsCanceled()) { FResult Result; Result.bCanceled=true; return Result; }
        if (!Trace) { FResult Result; Result.Error=TEXT("Generated navigation requires a BSP snapshot"); return Result; }
        return Build(*Trace,Inputs,Exclusions,MaxNodes,Cancel,Triggers,Destinations,Platforms,Supports,Pads);
    }, UE::Tasks::ETaskPriority::BackgroundNormal);
}
