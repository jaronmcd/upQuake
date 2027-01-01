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
#include "QuakeBotCombatMovement.h"
#include "QuakeBotArms.h"
#include "QuakeBotWalkProbe.h"
#include "QuakeCPlayerInput.h"
#include "QuakeCServer.h"
#include "QuakeCHullTrace.h"
#include "QuakeCUserMove.h"
#include "QuakeCvars.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    // Whether a way along Path, from where the bot stands at its first
    // point, keeps clear of the triggers CanWalk avoids: one the bot already
    // stands beside counts only where the way comes nearer it.
    bool ClearOfTriggers(FQuakeCServer& Server,TConstArrayView<FVector> Path,FQuakeBotCombatMovement::FProbeBatch* Batch,bool& bClear,FString& Error)
    {
        bClear=false;
        FQuakeBotCombatMovement::FProbeBatch Local; FQuakeBotCombatMovement::FProbeBatch& Snapshot=Batch ? *Batch : Local;
        if (!Snapshot.bCaptured)
        {
            if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Snapshot.Triggers,Error)) return false;
            Snapshot.bCaptured=true;
        }
        FBox Bounds(ForceInit);
        for (const FVector& Point : Path) Bounds+=FQuakeBotWalkProbe::TriggerMargin(Point);
        const FBox Here=FQuakeBotWalkProbe::TriggerMargin(Path[0]);
        bClear=!Snapshot.Triggers.ContainsByPredicate([&](const FBox& Trigger) {
            if (!Bounds.Intersect(Trigger)) return false;
            if (!Here.Intersect(Trigger)) return true;
            return FQuakeBotWalkProbe::ApproachesTrigger(Trigger,Path);
        });
        return true;
    }
}

FQuakeBotCombatMovement::FRange FQuakeBotCombatMovement::GetRange(uint32 Weapon,bool bAggressive,float Scale)
{
    FRange Range;
    switch (Weapon)
    {
        case 4096u: return {0.f,56.f}; // Axe needs actual melee reach.
        case 2u: Range={120.f,280.f}; break;
        case 4u: case 8u: Range={240.f,560.f}; break;
        // Out of its own blast, and well inside the arc's reach.
        case 16u: Range={220.f,420.f}; break;
        case 32u: Range={320.f,720.f}; break;
        case 64u: Range={180.f,480.f}; break;
        case FQuakeBotArms::Rail: Range={420.f,1000.f}; break;
        default: Range={160.f,360.f}; break;
    }
    if (bAggressive) { Range.Near*=.85f; Range.Far*=.85f; }
    if (Scale!=1.f && FMath::IsFinite(Scale) && Scale>0.f) { Range.Near*=Scale; Range.Far*=Scale; }
    return Range;
}

bool FQuakeBotCombatMovement::CanWalk(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch,bool bWade)
{
    bSafe=false; Error.Reset();
    if (!Trace.IsOwnedBy(Server) || Entity<1 || !Server.GetHost().IsAlive(Entity) || Origin.ContainsNaN() ||
        Direction.ContainsNaN() || !FMath::IsFinite(Distance) || Distance<=0.f || Distance>192.f)
    { Error=TEXT("Invalid combat movement probe"); return false; }
    const FVector Heading=Direction.GetSafeNormal2D();
    if (Heading.IsNearlyZero()) return true;
    const auto [Mins,Maxs]=Trace.StandingHull();
    auto FloorClear=[&](const FVector& Point,bool& bClear) {
        FQuakeCTraceResult Floor; int32 Contents=0; bClear=false;
        if (!Trace.TraceEntityHull(Point,Point-FVector(0,0,20),Mins,Maxs,0,Entity,Floor,Error) ||
            !Trace.PointContents(Point-FVector(0,0,23),Contents,Error)) return false;
        bClear=!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f && Floor.PlaneNormal.Z>=.7 && (Contents==-1 || (bWade && Contents==-3));
        return true;
    };
    const FVector Start=Origin+FVector(0,0,2),End=Start+Heading*Distance;
    FQuakeCTraceResult Sweep;
    if (!Trace.TraceEntityHull(Start,End,Mins,Maxs,0,Entity,Sweep,Error)) return false;
    if (Sweep.bStartSolid || Sweep.bAllSolid || Sweep.Fraction<1.f) return true;
    const int32 Samples=FMath::CeilToInt(Distance/16.f);
    for (int32 I=0; I<=Samples; ++I)
    {
        const FVector Point=FMath::Lerp(Start,End,static_cast<double>(I)/Samples);
        bool bClear=false; if (!FloorClear(Point,bClear)) return false;
        if (!bClear) return true;
    }
    // A clear wish direction alone does not account for carried momentum.
    // Forecast a short grounded turn with the same accelerator as live clients.
    FQuakeCDefinition VelocityField; uint32 VelocityWords[3]={}; float VelocityValues[3]={};
    if (!Server.GetProgram().FindField(TEXT("velocity"),VelocityField) ||
        !Server.GetHost().ReadEntityField(Entity,VelocityField.Offset,3,VelocityWords,Error)) return false;
    FMemory::Memcpy(VelocityValues,VelocityWords,sizeof(VelocityValues));
    FVector Velocity(VelocityValues[0],VelocityValues[1],VelocityValues[2]);
    if (Velocity.ContainsNaN()) { Error=TEXT("Invalid combat movement velocity"); return false; }
    if (Velocity.SizeSquared2D()>900.0*900.0 || FMath::Abs(Velocity.Z)>64.f) return true;
    Velocity.Z=0;
    const auto& Cvars=FQuakeCvars::Get();
    FQuakeCUserMoveConfig Config;
    Config.MaxSpeed=Cvars.GetFloat(TEXT("sv_maxspeed")); Config.Friction=Cvars.GetFloat(TEXT("sv_friction"));
    Config.EdgeFriction=Cvars.GetFloat(TEXT("edgefriction")); Config.StopSpeed=Cvars.GetFloat(TEXT("sv_stopspeed"));
    Config.Accelerate=Cvars.GetFloat(TEXT("sv_accelerate"));
    for (float Value : {Config.MaxSpeed,Config.Friction,Config.EdgeFriction,Config.StopSpeed,Config.Accelerate})
        if (!FMath::IsFinite(Value) || Value<0.f) { Error=TEXT("Invalid combat movement settings"); return false; }
    if (Config.MaxSpeed>900.f || Config.Friction>100.f || Config.EdgeFriction>16.f || Config.StopSpeed>1000.f || Config.Accelerate>100.f) return true;
    const double DirectionSpeed=Direction.Size2D();
    const float WishSpeed=DirectionSpeed<=1.001 ? 320.f : static_cast<float>(FMath::Min(320.0,DirectionSpeed));
    FQuakeCUserMoveInput Input; Input.BodyAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Heading.Y,Heading.X)),0);
    Input.ForwardMove=WishSpeed; Input.bOnGround=true;
    TArray<FVector,TInlineAllocator<16>> Path; Path.Add(Origin);
    FVector Position=Origin;
    for (double Elapsed=0; Elapsed<.2-1.e-6; )
    {
        Config.FrameTime=static_cast<float>(FMath::Min(1.0/72.0,.2-Elapsed));
        Input.Velocity=Velocity; Input.bEdgeDrop=false;
        if (!Velocity.IsNearlyZero())
        {
            const FVector Edge=Position+Velocity.GetSafeNormal2D()*16.0-FVector(0,0,24);
            FQuakeCTraceResult Floor;
            if (!Trace.TraceEntityHull(Edge,Edge-FVector(0,0,34),FVector::ZeroVector,FVector::ZeroVector,1,Entity,Floor,Error)) return false;
            Input.bEdgeDrop=Floor.Fraction==1.f;
        }
        if (!FQuakeCUserMove::Accelerate(Input,Config,Velocity,Error)) return false;
        Position+=Velocity*Config.FrameTime; Path.Add(Position); Elapsed+=Config.FrameTime;
    }
    // Combine collinear integration steps into sweeps no longer than 16 units.
    // Keep each curved step: BSP collision supports discrete hull sizes, so an
    // arbitrarily enlarged chord would select the wrong world collision hull.
    for (int32 First=0; First<Path.Num()-1; )
    {
        int32 Last=First+1; double Length=FVector::Dist(Path[First],Path[Last]);
        while (Last+1<Path.Num() && Length+FVector::Dist(Path[Last],Path[Last+1])<=16.0)
        { Length+=FVector::Dist(Path[Last],Path[Last+1]); ++Last; }
        const FVector Chord=Path[Last]-Path[First]; double Deviation=0;
        for (int32 I=First+1; I<Last; ++I)
        {
            const double Along=Chord.SizeSquared()>0 ? FMath::Clamp(FVector::DotProduct(Path[I]-Path[First],Chord)/Chord.SizeSquared(),0.0,1.0) : 0;
            Deviation=FMath::Max(Deviation,FVector::Dist(Path[I],Path[First]+Chord*Along));
        }
        if (Deviation>1.e-5) Last=First+1;
        FQuakeCTraceResult Turn;
        if (!Trace.TraceEntityHull(Path[First]+FVector(0,0,2),Path[Last]+FVector(0,0,2),
            Mins,Maxs,0,Entity,Turn,Error)) return false;
        if (Turn.bStartSolid || Turn.bAllSolid || Turn.Fraction<1.f) return true;
        bool bClear=false; if (!FloorClear(Path[Last]+FVector(0,0,2),bClear)) return false;
        if (!bClear) return true;
        First=Last;
    }
    FProbeBatch Local; FProbeBatch& Snapshot=Batch ? *Batch : Local;
    if (!Snapshot.bCaptured)
    {
        if (!FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(Server,Snapshot.Triggers,Error)) return false;
        Snapshot.bCaptured=true;
    }
    FBox Bounds(ForceInit);
    for (const FVector Point : {Origin,Origin+Heading*Distance}) Bounds+=FQuakeBotWalkProbe::TriggerMargin(Point);
    for (const FVector& Point : Path) Bounds+=FQuakeBotWalkProbe::TriggerMargin(Point);
    // A trigger the bot already stands beside only closes the ways nearer it.
    const FVector Straight[2]={Origin,Origin+Heading*Distance};
    const FBox Here=FQuakeBotWalkProbe::TriggerMargin(Origin);
    bSafe=!Snapshot.Triggers.ContainsByPredicate([&](const FBox& Trigger) {
        if (!Bounds.Intersect(Trigger)) return false;
        if (!Here.Intersect(Trigger)) return true;
        return FQuakeBotWalkProbe::ApproachesTrigger(Trigger,Straight) || FQuakeBotWalkProbe::ApproachesTrigger(Trigger,Path);
    });
    return true;
}

bool FQuakeBotCombatMovement::CanWalkStairs(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch,bool bWade)
{
    bSafe=false; Error.Reset();
    if (!Trace.IsOwnedBy(Server) || Entity<1 || !Server.GetHost().IsAlive(Entity) || Origin.ContainsNaN() ||
        Direction.ContainsNaN() || !FMath::IsFinite(Distance) || Distance<=0.f || Distance>192.f)
    { Error=TEXT("Invalid stair walk probe"); return false; }
    const FVector Heading=Direction.GetSafeNormal2D();
    if (Heading.IsNearlyZero()) return true;
    const auto [Mins,Maxs]=Trace.StandingHull();
    constexpr double Step=18.0;
    TArray<FVector,TInlineAllocator<16>> Path; Path.Add(Origin);
    FVector Position=Origin;
    const int32 Samples=FMath::CeilToInt(Distance/16.f);
    for (int32 I=1; I<=Samples; ++I)
    {
        // Up a step's height, across, and down onto the floor there: no
        // floor within a step below where it started is a ledge, not a stair.
        const FVector Ahead=Origin+Heading*(static_cast<double>(Distance)*I/Samples);
        const FVector Raised=Position+FVector(0,0,Step),Across(Ahead.X,Ahead.Y,Raised.Z);
        FQuakeCTraceResult Hit;
        if (!Trace.TraceEntityHull(Position,Raised,Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return true;
        if (!Trace.TraceEntityHull(Raised,Across,Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return true;
        if (!Trace.TraceEntityHull(Across,Across-FVector(0,0,Step*2),Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction>=1.f || Hit.PlaneNormal.Z<.7) return true;
        int32 Contents=0;
        if (!Trace.PointContents(Hit.EndPosition-FVector(0,0,23),Contents,Error)) return false;
        if (Contents!=-1 && !(bWade && Contents==-3)) return true;
        Position=Hit.EndPosition; Path.Add(Position);
    }
    return ClearOfTriggers(Server,Path,Batch,bSafe,Error);
}

bool FQuakeBotCombatMovement::CanSwim(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch)
{
    bSafe=false; Error.Reset();
    if (!Trace.IsOwnedBy(Server) || Entity<1 || !Server.GetHost().IsAlive(Entity) || Origin.ContainsNaN() ||
        Direction.ContainsNaN() || !FMath::IsFinite(Distance) || Distance<=0.f || Distance>192.f)
    { Error=TEXT("Invalid swim probe"); return false; }
    const FVector Heading=Direction.GetSafeNormal2D();
    if (Heading.IsNearlyZero()) return true;
    const FVector End=Origin+Heading*static_cast<double>(Distance);
    const auto [Mins,Maxs]=Trace.StandingHull();
    FQuakeCTraceResult Sweep;
    if (!Trace.TraceEntityHull(Origin,End,Mins,Maxs,0,Entity,Sweep,Error)) return false;
    if (Sweep.bStartSolid || Sweep.bAllSolid || Sweep.Fraction<1.f) return true;
    const int32 Samples=FMath::CeilToInt(Distance/16.f);
    for (int32 I=1; I<=Samples; ++I)
    {
        const FVector Point=FMath::Lerp(Origin,End,static_cast<double>(I)/Samples);
        for (const double Height : {-23.0,4.0})
        {
            int32 Contents=0;
            if (!Trace.PointContents(Point+FVector(0,0,Height),Contents,Error)) return false;
            if (Contents!=-1 && Contents!=-3) return true;
        }
    }
    const FVector Path[2]={Origin,End};
    return ClearOfTriggers(Server,Path,Batch,bSafe,Error);
}

bool FQuakeBotCombatMovement::CanDrop(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch,FVector* OutLanding)
{
    bSafe=false; Error.Reset();
    if (!Trace.IsOwnedBy(Server) || Entity<1 || !Server.GetHost().IsAlive(Entity) || Origin.ContainsNaN() ||
        Direction.ContainsNaN() || !FMath::IsFinite(Distance) || Distance<=0.f || Distance>192.f)
    { Error=TEXT("Invalid drop probe"); return false; }
    const FVector Heading=Direction.GetSafeNormal2D();
    if (Heading.IsNearlyZero()) return true;
    const auto [Mins,Maxs]=Trace.StandingHull();
    constexpr double Step=18.0,MaxFall=240.0;
    // Look for the edge before predicting the run: most ways meet a wall or
    // keep their floor, and cost a few traces.
    const int32 Samples=FMath::CeilToInt(Distance/16.f);
    const FVector Start=Origin+FVector(0,0,2);
    bool bEdge=false;
    for (int32 I=1; I<=Samples && !bEdge; ++I)
    {
        const FVector From=Start+Heading*(static_cast<double>(Distance)*(I-1)/Samples),To=Start+Heading*(static_cast<double>(Distance)*I/Samples);
        FQuakeCTraceResult Hit;
        if (!Trace.TraceEntityHull(From,To,Mins,Maxs,0,Entity,Hit,Error)) return false;
        if (Hit.bStartSolid || Hit.bAllSolid || Hit.Fraction<1.f) return true;
        if (!Trace.TraceEntityHull(To,To-FVector(0,0,Step+2),Mins,Maxs,0,Entity,Hit,Error)) return false;
        bEdge=Hit.Fraction>=1.f;
    }
    if (!bEdge) return true;
    // Run at a point well past the edge and well below it, as far as a run
    // of that length and a fall from MaxFall take (about 1.5 s), and find
    // where it comes down: the first frame, once below the ledge by more
    // than a step, that hardly falls.
    TArray<FVector> Path; bool bArrived=false;
    const FVector Far=Origin+Heading*(static_cast<double>(Distance)+256.0)-FVector(0,0,MaxFall);
    if (!FQuakeBotWalkProbe::Simulate(Trace,Origin,Far,bArrived,Error,Entity,nullptr,nullptr,108,&Path)) return false;
    int32 Landed=INDEX_NONE;
    for (int32 I=1; I<Path.Num(); ++I)
    {
        if (Path[I].Z>=Origin.Z-Step) continue;
        if (Path[I].Z<Origin.Z-MaxFall) return true;
        if (FMath::Abs(Path[I].Z-Path[I-1].Z)<1.0) { Landed=I; break; }
    }
    if (Landed==INDEX_NONE) return true;
    int32 Contents=0;
    if (!Trace.PointContents(Path[Landed]-FVector(0,0,23),Contents,Error)) return false;
    if (Contents!=-1) return true;
    Path.SetNum(Landed+1);
    if (!ClearOfTriggers(Server,Path,Batch,bSafe,Error)) return false;
    if (bSafe && OutLanding) *OutLanding=Path[Landed];
    return true;
}

bool FQuakeBotCombatMovement::BurningRoom(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Origin,const FVector& Direction,double Most,double& OutRoom,FString& Error,TConstArrayView<FBox> Voids,double Step)
{
    OutRoom=Most; Error.Reset();
    const FVector Heading=Direction.GetSafeNormal2D();
    if (!Trace.IsOwnedBy(Server) || Entity<1 || Origin.ContainsNaN() || Heading.ContainsNaN() || !FMath::IsFinite(Most) || Most<0.0 || Most>512.0 ||
        !(Step>=4.0 && Step<=32.0))
    { Error=TEXT("Invalid burning room probe"); return false; }
    if (Heading.IsNearlyZero()) return true;
    // Most of the time nothing burns anywhere near, and nothing need be traced.
    bool bNear=false;
    const FVector Reach(Most+32.0,Most+32.0,0.0);
    if (!Trace.IsBurningNear(FBox(Origin-Reach-FVector(0,0,1024),Origin+Reach+FVector(0,0,64)),bNear,Error)) return false;
    // A void may be thousands of units down.
    constexpr double Deep=8192.0;
    const bool bVoid=Voids.ContainsByPredicate([&](const FBox& Void) {
        return Void.Intersect(FBox(Origin-Reach-FVector(0,0,Deep),Origin+Reach)); });
    if (!bNear && !bVoid) return true;
    const auto [Mins,Maxs]=Trace.StandingHull();
    FVector Last=Origin+FVector(0,0,2);
    for (double Along=Step; Along<=Most; Along+=Step)
    {
        const FVector Point=Origin+FVector(0,0,2)+Heading*Along;
        FQuakeCTraceResult Sweep,Floor;
        if (!Trace.TraceEntityHull(Last,Point,Mins,Maxs,0,Entity,Sweep,Error)) return false;
        // A wall stops a throw.
        if (Sweep.bStartSolid || Sweep.bAllSolid || Sweep.Fraction<1.f) return true;
        if (!Trace.TraceEntityHull(Point,Point-FVector(0,0,20),Mins,Maxs,0,Entity,Floor,Error)) return false;
        if (!Floor.bStartSolid && !Floor.bAllSolid && Floor.Fraction<1.f) { Last=Point; continue; }
        // Over the edge: what it comes down in, through any liquid to the floor under it.
        FQuakeCTraceResult Fall; int32 Contents=0;
        if (!Trace.TraceEntityHull(Point,Point-FVector(0,0,bVoid ? Deep : 1024.0),Mins,Maxs,0,Entity,Fall,Error)) return false;
        if (Fall.bStartSolid || Fall.bAllSolid) return true;
        if (bVoid)
        {
            FBox Column(ForceInit); Column+=Point+Maxs; Column+=Fall.EndPosition+Mins;
            if (Voids.ContainsByPredicate([&](const FBox& Void) { return Void.Intersect(Column); })) { OutRoom=Along-Step; return true; }
        }
        if (!Trace.PointContents(Fall.EndPosition-FVector(0,0,23),Contents,Error)) return false;
        if (Contents==-4 || Contents==-5) OutRoom=Along-Step;
        return true;
    }
    return true;
}

bool FQuakeBotCombatMovement::CaptureVoids(FQuakeCServer& Server,TArray<FBox>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    const auto& Program=Server.GetProgram(); auto& Host=Server.GetHost();
    FQuakeCDefinition Class,Damage,Min,Max;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("dmg"),Damage) ||
        !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max)) return true;
    for (int32 Entity=Server.GetMaxClients()+1; Entity<Host.GetEntityCount(); ++Entity)
    {
        if (!Host.IsAlive(Entity)) continue;
        uint32 Word=0,Hurts=0,Words[6]; float Deals=0,V[6];
        if (!Host.ReadEntityField(Entity,Class.Offset,1,&Word,Error)) return false;
        if (Word>MAX_int32 || Server.GetRuntime().GetString(static_cast<int32>(Word))!=TEXT("trigger_hurt")) continue;
        // One is off for a moment after it has killed someone: it's there all the same.
        if (!Host.ReadEntityField(Entity,Damage.Offset,1,&Hurts,Error) || !Host.ReadEntityField(Entity,Min.Offset,3,Words,Error) ||
            !Host.ReadEntityField(Entity,Max.Offset,3,Words+3,Error)) return false;
        FMemory::Memcpy(&Deals,&Hurts,sizeof(Deals)); FMemory::Memcpy(V,Words,sizeof(V));
        const FVector A(V[0],V[1],V[2]),B(V[3],V[4],V[5]);
        if (Deals>=300.f && !A.ContainsNaN() && !B.ContainsNaN()) Out.Add(FBox(A,B));
    }
    return true;
}

void FQuakeBotCombatMovement::ApplyWorldMove(const FVector& Move,FQuakeCPlayerCommand& Command)
{
    const double Yaw=FMath::DegreesToRadians(Command.ViewAngles.Y);
    // Quake's dry movement uses body pitch, which is one third of view pitch.
    const double Pitch=FMath::Max(.5,FMath::Cos(FMath::DegreesToRadians(Command.ViewAngles.X/3.0)));
    Command.ForwardMove=static_cast<float>(FMath::Clamp((Move.X*FMath::Cos(Yaw)+Move.Y*FMath::Sin(Yaw))/Pitch,-320.0,320.0));
    Command.SideMove=static_cast<float>(FMath::Clamp(Move.X*FMath::Sin(Yaw)-Move.Y*FMath::Cos(Yaw),-320.0,320.0));
}

FVector FQuakeBotCombatMovement::SwimWish(const FQuakeCPlayerCommand& Command)
{
    const double Yaw=FMath::DegreesToRadians(Command.ViewAngles.Y),Pitch=FMath::DegreesToRadians(Command.ViewAngles.X);
    const FVector Forward(FMath::Cos(Pitch)*FMath::Cos(Yaw),FMath::Cos(Pitch)*FMath::Sin(Yaw),-FMath::Sin(Pitch));
    const FVector Right(FMath::Sin(Yaw),-FMath::Cos(Yaw),0);
    return Forward*Command.ForwardMove+Right*Command.SideMove+FVector(0,0,Command.UpMove);
}

void FQuakeBotCombatMovement::ApplySwimMove(const FVector& Move,FQuakeCPlayerCommand& Command)
{
    const double Yaw=FMath::DegreesToRadians(Command.ViewAngles.Y),Pitch=FMath::DegreesToRadians(Command.ViewAngles.X);
    const double Forward=FMath::Clamp((Move.X*FMath::Cos(Yaw)+Move.Y*FMath::Sin(Yaw))/FMath::Max(.25,FMath::Cos(Pitch)),-320.0,320.0);
    Command.ForwardMove=static_cast<float>(Forward);
    Command.SideMove=static_cast<float>(FMath::Clamp(Move.X*FMath::Sin(Yaw)-Move.Y*FMath::Cos(Yaw),-320.0,320.0));
    // The climb the pitched forward move makes, taken back out.
    Command.UpMove=static_cast<float>(FMath::Clamp(Move.Z+FMath::Sin(Pitch)*Forward,-320.0,320.0));
}

/*
How people strafe in recorded duels (dm2, dm4 and dm6, 21 recordings, an hour
of fighting in sight, measured by bots/tools/demo_combat.py): a side is held
for a time spread log-normally, half of them under half a second, one in ten
under 0.2 and one in ten over 1.2; the move is seldom straight sideways but
leans toward the enemy or away, a third of the way round from sideways at the
median, toward a little more often than away; and it's at full speed, about
310 units a second, near or far. A side is held from the reversal that starts
it to the next, so what's drawn here is a little longer than what's measured:
the bot's other turns (blocked sides, dodges) come between.
*/
static constexpr float HoldMedian=.6f,HoldSpread=.75f;	// at skill 3: the median, and the spread of its log
static constexpr float LeanLimit=66.f;  // degrees off sideways at most

float FQuakeBotCombatMovement::DrawHold(float Skill)
{
    // Below skill 3 a side is held longer, by as much as the old fixed beat was (0.65 s to 1.5).
    const float Slower=FMath::Lerp(1.5f,.65f,FMath::Clamp(Skill/3.f,0.f,1.f))/.65f;
    const float U=FMath::Max(Random.FRand(),1.e-6f),V=Random.FRand();
    const float Normal=FMath::Sqrt(-2.f*FMath::Loge(U))*FMath::Cos(2.f*PI*V);
    return FMath::Clamp(HoldMedian*Habits.HoldScale*Slower*FMath::Exp(HoldSpread*Normal),.12f,4.f);
}

float FQuakeBotCombatMovement::DrawLean(bool bReversing)
{
    // Grounded strafing within weapon range (tools/demo_input.py). Players
    // press in more with lightning than with rockets or the shotgun.
    const float WeaponBias=LastWeapon==64u ? .62f : (LastWeapon==32u || LastWeapon==1u) ? .52f : .55f;
    const float Base=WeaponBias+Habits.PressOffset;
    // Across a planned side change, players also tend to change depth.
    // Reduce the chance of repeating the last lean, preserving Base over
    // a run of turns: the mean correction is zero when P(toward) = Base.
    const float Toward=bReversing ? Base+.15f*(Base-(Lean>0.f ? 1.f : 0.f)) : Base;
    const float Angle=FMath::DegreesToRadians(Random.FRandRange(0.f,LeanLimit));
    return FMath::Sin(Angle)*(Random.FRand()<Toward ? 1.f : -1.f);
}

/*
How people jump while they fight (bots/tools/demo_input.py, over 84 QuakeWorld
recordings and 30 of NetQuake, each player's moves as the server ran them):
with someone in sight a median player jumped 5 times a minute in NetQuake and
10 in QuakeWorld, 2 to 14 a minute between players; a bot never did. Nearly
nine jumps in ten stood alone, not in a run of bunny hops, and they came in
spells: from one jump in a fight to the next took a median 2.4 seconds, a
tenth under 0.8 and a tenth over 7.7, while whole fights went by without
one. The key was held a median 0.13 seconds.
*/
static constexpr float HopShare=.75f;					// of a fight's spells, at skill 3, the ones of hopping
static constexpr float HopSpellMedian=6.f,HopSpellSpread=.6f;	// how long a spell lasts
static constexpr float HopGapMedian=2.4f,HopGapSpread=.9f;		// from one hop to the next, takeoff to takeoff
static constexpr float HopPress=.13f;
static constexpr double JumpSpeed=270.0;				// QuakeC's PlayerJump

static float LogNormal(FRandomStream& Random,float Median,float Spread)
{
    const float U=FMath::Max(Random.FRand(),1.e-6f),V=Random.FRand();
    return Median*FMath::Exp(Spread*FMath::Sqrt(-2.f*FMath::Loge(U))*FMath::Cos(2.f*PI*V));
}

bool FQuakeBotCombatMovement::ClearOfHazards(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,TConstArrayView<FVector> Path,
    bool& bClear,FString& Error)
{
    bClear=false;
    const auto [Mins,Maxs]=Trace.StandingHull();
    // Nowhere near lava or slime. In the air a bot can't hold its ground
    // against a hit: on dm4 one hopping along the edge of a lava pit was
    // shafted in the air, lost 270 units a second of its 320 and dropped in.
    // So none within a knock's reach of any point of the flight.
    FBox Flight(ForceInit);
    for (const FVector& Point : Path) Flight+=Point;
    bool bBurning=false;
    if (!Trace.IsBurningNear(FBox(Flight.Min-FVector(KnockRoom,KnockRoom,1024.0),Flight.Max+FVector(KnockRoom,KnockRoom,64.0)),bBurning,Error)) return false;
    if (bBurning)
    {
        // A pool under a solid upper storey cannot catch a knocked player.
        // Reject nearby liquid at foot height, then require solid world
        // support under the entire knockback area, including both edges.
        const FVector Low=Flight.Min-FVector(KnockRoom,KnockRoom,64);
        const FVector High=Flight.Max+FVector(KnockRoom,KnockRoom,64);
        if (!Trace.IsBurningNear(FBox(Low,High),bBurning,Error)) return false;
        if (bBurning) return true;
        const int32 NX=FMath::CeilToInt((High.X-Low.X)/24.0);
        const int32 NY=FMath::CeilToInt((High.Y-Low.Y)/24.0);
        for (int32 X=0; X<=NX; ++X)
            for (int32 Y=0; Y<=NY; ++Y)
            {
                const FVector At(Low.X+(High.X-Low.X)*X/NX,Low.Y+(High.Y-Low.Y)*Y/NY,Path[0].Z+18.);
                FQuakeCTraceResult Support;
                if (!Trace.TraceWorldHull(At,At-FVector(0,0,58),Mins,Maxs,Support,Error)) return false;
                if (!Support.bStartSolid && !Support.bAllSolid &&
                    (Support.Fraction>=1.f || Support.PlaneNormal.Z<.7)) return true;
            }
    }
    return ClearOfTriggers(Server,Path,nullptr,bClear,Error);
}

bool FQuakeBotCombatMovement::Hop(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
    const FVector& Enemy,float Near,const FVector& Move,float Time,float Skill,bool& bOutJump,FString& Error)
{
    bOutJump=false; Error.Reset();
    if (!Trace.IsOwnedBy(Server) || Entity<1 || Origin.ContainsNaN() || Enemy.ContainsNaN() || Move.ContainsNaN() ||
        !FMath::IsFinite(Near) || !FMath::IsFinite(Time) || !FMath::IsFinite(Skill))
    { Error=TEXT("Invalid combat hop state"); return false; }
    if (HopEntity!=Entity) { HopEntity=Entity; HopRandom.Initialize(104729*Entity+7); HopSpellUntil=-1.f; }
    // A fight taken up again after a pause starts a spell of its own.
    if (Time<LastHopThink || Time-LastHopThink>2.f) HopSpellUntil=-1.f;
    LastHopThink=Time;
    // In rooms with few safe takeoffs, check short openings more often.
    bool Constrained=false;
    if (Time<HopSpellUntil && (!bHopSpell || Time<NextHopTime)) return true;
    if (!Trace.IsBurningNear(FBox(Origin-FVector(384,384,1024),Origin+FVector(384,384,64)),Constrained,Error)) return false;
    if (Time>=HopSpellUntil)
    {
        bHopSpell=HopRandom.FRand()<HopShare*Habits.HopScale*FMath::Clamp(Skill/3.f,0.f,1.f);
        HopSpellUntil=Time+FMath::Clamp(LogNormal(HopRandom,HopSpellMedian,HopSpellSpread),1.5f,30.f);
        NextHopTime=Time+(Constrained ? HopRandom.FRandRange(.08f,.55f) : HopRandom.FRandRange(.1f,1.2f));
    }
    if (!bHopSpell || Time<NextHopTime) return true;
    // A hop refused here is tried again shortly, from wherever the strafe has gone.
    NextHopTime=Time+(Constrained ? .12f : .25f);
    FQuakeCDefinition WaterField,VelocityField; uint32 WaterWord=0,VelocityWords[3]={}; float WaterLevel=0.f,VelocityValues[3]={};
    if (!Server.GetProgram().FindField(TEXT("waterlevel"),WaterField) || !Server.GetProgram().FindField(TEXT("velocity"),VelocityField) ||
        !Server.GetHost().ReadEntityField(Entity,WaterField.Offset,1,&WaterWord,Error) ||
        !Server.GetHost().ReadEntityField(Entity,VelocityField.Offset,3,VelocityWords,Error)) return false;
    FMemory::Memcpy(&WaterLevel,&WaterWord,sizeof(WaterLevel)); FMemory::Memcpy(VelocityValues,VelocityWords,sizeof(VelocityValues));
    FVector Velocity(VelocityValues[0],VelocityValues[1],0);
    if (!FMath::IsFinite(WaterLevel) || Velocity.ContainsNaN()) { Error=TEXT("Invalid combat hop state"); return false; }
    // Out of the water, on the move, and going where the strafe goes.
    if (WaterLevel>0.f || Move.Size2D()<100.0 || Velocity.Size2D()<(Constrained ? 100. : 150.) || Velocity.Size2D()>500.0 ||
        FVector::DotProduct(Velocity.GetSafeNormal2D(),Move.GetSafeNormal2D())<(Constrained ? .25 : .5)) return true;
    // This frame's push from the keys, then the jump, as the server runs them.
    const auto& Cvars=FQuakeCvars::Get();
    FQuakeCUserMoveConfig Config;
    Config.MaxSpeed=Cvars.GetFloat(TEXT("sv_maxspeed")); Config.Friction=Cvars.GetFloat(TEXT("sv_friction"));
    Config.EdgeFriction=Cvars.GetFloat(TEXT("edgefriction")); Config.StopSpeed=Cvars.GetFloat(TEXT("sv_stopspeed"));
    Config.Accelerate=Cvars.GetFloat(TEXT("sv_accelerate")); Config.FrameTime=1.f/72.f;
    const double Gravity=Cvars.GetFloat(TEXT("sv_gravity"));
    for (float Value : {Config.MaxSpeed,Config.Friction,Config.EdgeFriction,Config.StopSpeed,Config.Accelerate})
        if (!FMath::IsFinite(Value) || Value<0.f) { Error=TEXT("Invalid combat hop settings"); return false; }
    if (!FMath::IsFinite(Gravity) || Gravity<400.0 || Gravity>1600.0 || Config.MaxSpeed>900.f || Config.Accelerate>100.f) return true;
    FQuakeCUserMoveInput Input; Input.BodyAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Move.Y,Move.X)),0);
    Input.ForwardMove=static_cast<float>(FMath::Min(Move.Size2D(),320.0)); Input.bOnGround=true; Input.Velocity=Velocity;
    if (!FQuakeCUserMove::Accelerate(Input,Config,Velocity,Error)) return false;
    Velocity.Z=JumpSpeed;
    // The flight, swept as the body flies, a frame in two: nothing met on
    // the way up or across, a floor under every point of it within a step
    // or two of where it left, and down on one of those, dry, by a second.
    // Water is no harm, but a swimmer's fight is another's.
    const auto [Mins,Maxs]=Trace.StandingHull();
    TArray<FVector,TInlineAllocator<40>> Path; Path.Add(Origin);
    FVector Position=Origin,Landing=FVector::ZeroVector; bool bLanded=false;
    constexpr double Step=1.0/36.0;
    for (double Elapsed=Step; Elapsed<=1.0+1.e-6 && !bLanded; Elapsed+=Step)
    {
        const FVector Next=Origin+FVector(Velocity.X*Elapsed,Velocity.Y*Elapsed,Velocity.Z*Elapsed-.5*Gravity*Elapsed*Elapsed);
        FQuakeCTraceResult Sweep;
        if (!Trace.TraceEntityHull(Position,Next,Mins,Maxs,0,Entity,Sweep,Error)) return false;
        if (Sweep.bStartSolid || Sweep.bAllSolid) return true;
        if (Sweep.Fraction<1.f)
        {
            if (Next.Z>=Position.Z || Sweep.PlaneNormal.Z<.7) return true;
            Landing=Sweep.EndPosition; bLanded=true;
        }
        else Position=Next;
        const FVector& Point=bLanded ? Landing : Position;
        Path.Add(Point);
        FQuakeCTraceResult Floor; int32 Contents=0;
        if (!Trace.TraceEntityHull(Point,FVector(Point.X,Point.Y,FMath::Min(Point.Z,Origin.Z)-40.0),Mins,Maxs,0,Entity,Floor,Error)) return false;
        if (Floor.bStartSolid || Floor.bAllSolid || Floor.Fraction>=1.f || Floor.PlaneNormal.Z<.7) return true;
        if (!Trace.PointContents(Floor.EndPosition-FVector(0,0,23),Contents,Error)) return false;
        if (Contents!=-1) return true;
    }
    if (!bLanded || Landing.Z<Origin.Z-40.0) return true;
    // Down no nearer the opponent than the bot keeps to: a hop toward it
    // covers 200 units it can't stop short of, and lands a bot with a rocket
    // launcher inside its own blast.
    const double Kept=FMath::Min(double(Near),FVector::Dist2D(Origin,Enemy));
    if (FVector::Dist2D(Landing,Enemy)<Kept) return true;
    bool bClear=false;
    if (!ClearOfHazards(Server,Trace,Entity,Path,bClear,Error)) return false;
    if (!bClear) return true;
    if (!Voids.IsEmpty())
    {
        // Nor where a hit as it lands throws it into the void.
        double Room=KnockRoom;
        if (!BurningRoom(Server,Trace,Entity,Landing,Landing-Enemy,KnockRoom,Room,Error,Voids)) return false;
        if (Room<KnockRoom) return true;
    }
    bOutJump=true; ++Hops;
    HopHeldUntil=Time+HopPress;
    HopLanding=Landing;
    HopLandingTime=Time+float((Path.Num()-1)*Step);
    // Occasionally try again at landing. Hop is called on the ground,
    // so the next jump still needs a fresh sweep and a safe landing.
    const bool bFollow=HopRandom.FRand()<Habits.QuickHopChance;
    NextHopTime=Time+(bFollow ? .45f : FMath::Clamp(LogNormal(HopRandom,HopGapMedian,HopGapSpread),.8f,12.f));
    return true;
}

// Correct sideways drift toward the swept landing without braking the run.
// Quake caps the component along an air move at 30 units/s. Stop steering
// after a hard hit or when the planned landing is no longer ahead.
void FQuakeBotCombatMovement::SteerHop(const FVector& Origin,const FVector& Velocity,float Time,FQuakeCPlayerCommand& Command) const
{
    const double Left=HopLandingTime-Time;
    if (Left<=.05 || Left>1.0 || Velocity.Size2D()<80.) return;
    const FVector Ahead=Velocity.GetSafeNormal2D();
    const FVector Side(-Ahead.Y,Ahead.X,0);
    const FVector To=HopLanding-Origin;
    const double Drift=FVector::DotProduct(To,Side);
    if (FVector::DotProduct(To,Ahead)<=0 || FMath::Abs(Drift)>32. || FMath::Abs(Drift)<2.) return;
    ApplyWorldMove(Side*FMath::Clamp(Drift/Left,-30.,30.),Command);
}

void FQuakeBotCombatMovement::Reset()
{
    HopLandingTime=HopHeldUntil=-1.f;
    LastWeapon=0; RangeDirection=0; LastTime=-1.f; NextStrafeTime=0.f;
    SideBlockedSince=SideCommittedUntil=KeptUntil=-1.f; bHasStrafePlan=false;
}

const TCHAR* FQuakeBotCombatMovement::GetActivity() const
{
    return RangeDirection>0 ? TEXT("closing weapon range") : RangeDirection<0 ? TEXT("opening weapon range") : TEXT("holding weapon range");
}

bool FQuakeBotCombatMovement::Update(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
    const FVector& Enemy,uint32 Weapon,bool bAggressive,float Time,float Skill,FVector& OutMove,FString& Error,float RangeScale)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeBotCombatMove);
    OutMove=FVector::ZeroVector; Error.Reset();
    if (Origin.ContainsNaN() || Enemy.ContainsNaN() || !FMath::IsFinite(Time) || !FMath::IsFinite(Skill))
    { Error=TEXT("Invalid combat spacing state"); return false; }
    if (Time<LastTime || LastWeapon!=Weapon) Reset();
    LastTime=Time; LastWeapon=Weapon;
    const double Distance=FVector::Dist2D(Origin,Enemy);
    const FRange Range=GetRange(Weapon,bAggressive,RangeScale);
    if (Distance<Range.Near) RangeDirection=-1;
    else if (Distance>Range.Far) RangeDirection=1;
    else if ((RangeDirection>0 && Distance<Range.Far*.9f) || (RangeDirection<0 && Distance>Range.Near*1.1f)) RangeDirection=0;
    const FVector Toward=(Enemy-Origin).GetSafeNormal2D(),Right(Toward.Y,-Toward.X,0);
    if (!bHasStrafePlan)
    {
        // A brief handoff must not pick a new side from the wall-clock phase.
        if (StrafeEntity!=Entity) { StrafeEntity=Entity; StrafeSign=(Entity&1) ? 1 : -1; Random.Initialize(7919*Entity+1); }
        // A fight starts on the side the bot is already going, as a person's
        // does; one taken up from a standstill, on the side it last went.
        FQuakeCDefinition Field; uint32 Words[3]={}; float Values[3]={};
        if (!Server.GetProgram().FindField(TEXT("velocity"),Field) ||
            !Server.GetHost().ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values));
        const double Across=Values[0]*Right.X+Values[1]*Right.Y;
        if (FMath::IsFinite(Across) && FMath::Abs(Across)>=80.0) StrafeSign=Across>0 ? 1 : -1;
        bHasStrafePlan=true;
        NextStrafeTime=Time+DrawHold(Skill); SideCommittedUntil=Time+.35f;
        Lean=DrawLean(false);
    }
    // Lava or slime behind, away from the enemy, is where a hit throws the
    // bot: a lightning gun's every hit pushes it 240 units a second, and a
    // rocket's more. On dm4's walk between two lava pits, bots fighting
    // someone on the bridge to the north backed off to the south edge, or
    // strafed across the walk to it, and stood there until they were hit
    // in. With less floor than KnockRoom behind it, a bot doesn't back
    // away, leans toward the enemy the more, the less room there is, and
    // takes no side that leaves it less.
    double Behind=KnockRoom;
    if (!BurningRoom(Server,Trace,Entity,Origin,-Toward,KnockRoom,Behind,Error,Voids)) return false;
    const float Pressed=Behind<KnockRoom ? static_cast<float>(1.0-Behind/KnockRoom) : 0.f;
    if (Pressed>0.f && RangeDirection<0) RangeDirection=0;
    const auto Leaning=[&](float SideLean) { return Pressed>0.f ? FMath::Max(SideLean,Pressed) : SideLean; };
    const float RadialSpeed=RangeDirection>0 ? (bAggressive ? 300.f : 260.f) : -280.f;
    // Within its range the bot strafes at full speed, leaning as the side was drawn to.
    const float StrafeSpeed=FMath::Lerp(130.f,320.f,FMath::Clamp(Skill/3.f,0.f,1.f));
    const float SideSpeed=Weapon==4096u ? 0.f : RangeDirection==0 ? StrafeSpeed*FMath::Sqrt(1.f-FMath::Square(Leaning(Lean))) : 90.f;
    const auto RadialFor=[&](float SideLean) {
        return RangeDirection!=0 ? Toward*RadialSpeed : Weapon==4096u ? FVector::ZeroVector : Toward*(StrafeSpeed*Leaning(SideLean));
    };
    const FVector Radial=RadialFor(Lean);
    FProbeBatch Batch;
    const FVector Side=Right*SideSpeed*StrafeSign,Preferred=Radial+Side;
    // In the water a swimmer's moves are swept, as no floor holds it up,
    // and a wader's walked: each refused every move, and bots fighting in
    // dm3's pool stood there for up to 23 seconds.
    FQuakeCDefinition WaterField; uint32 WaterWord=0; float WaterLevel=0.f;
    if (!Server.GetProgram().FindField(TEXT("waterlevel"),WaterField) ||
        !Server.GetHost().ReadEntityField(Entity,WaterField.Offset,1,&WaterWord,Error)) return false;
    FMemory::Memcpy(&WaterLevel,&WaterWord,sizeof(WaterLevel));
    if (!FMath::IsFinite(WaterLevel)) { Error=TEXT("Invalid combat water level"); return false; }
    const bool bSwim=WaterLevel>=2.f,bWade=WaterLevel>0.f;
    const auto Safe=[&](const FVector& Move,bool& bSafe,bool bStairs=false) {
        bSafe=false;
        if (Move.IsNearlyZero() || (bSwim && bStairs)) return true;
        if (!(bSwim ? CanSwim(Server,Trace,Entity,Origin,Move,48.f,bSafe,Error,&Batch)
            : bStairs ? CanWalkStairs(Server,Trace,Entity,Origin,Move,48.f,bSafe,Error,&Batch,bWade)
            : CanWalk(Server,Trace,Entity,Origin,Move,48.f,bSafe,Error,&Batch,bWade))) return false;
        if (!bSafe || Pressed<=0.f) return true;
        double After=KnockRoom;
        if (!BurningRoom(Server,Trace,Entity,Origin+Move.GetSafeNormal2D()*48.0,-Toward,KnockRoom,After,Error,Voids)) return false;
        bSafe=After>=KnockRoom || After>=Behind-1.0;
        return true;
    };
    const auto Accept=[&](const FVector& Move) {
        OutMove=Move.GetClampedToMaxSize(320.f);
    };
    // A way the fan below found is kept a while, as a side is. Found
    // afresh each frame it swung from one to another as the enemy moved,
    // and the way wanted opened and closed with every step: on dm3 bots
    // closing on someone in the pool below, across a drop, turned north,
    // south-west and south-east by turns, frame by frame, and stood
    // shuffling for seconds.
    if (Time<KeptUntil)
    {
        bool bSafe=false;
        if (!Safe(Kept,bSafe,bKeptStairs)) return false;
        if (bSafe) { Accept(Kept); return true; }
        KeptUntil=-1.f;
    }
    bool bPreferredSafe=false;
    if (!Safe(Preferred,bPreferredSafe)) return false;
    if (Preferred.IsNearlyZero()) { SideBlockedSince=-1.f; return true; }
    if (bPreferredSafe)
    {
        SideBlockedSince=-1.f;
        // Planned duelling changes remain deliberate. Check the new side
        // before committing; an unsafe proposal cannot replace a safe one.
        if (SideSpeed>0 && Time>=NextStrafeTime && Time>=SideCommittedUntil)
        {
            const float NextLean=DrawLean(true);
            const FVector Opposite=RadialFor(NextLean)-Right*(StrafeSpeed*FMath::Sqrt(1.f-FMath::Square(Leaning(NextLean)))*StrafeSign);
            const FVector Turn=RangeDirection==0 ? Opposite : Radial-Side;
            bool bOppositeSafe=false;
            if (!Safe(Turn,bOppositeSafe)) return false;
            if (bOppositeSafe)
            {
                StrafeSign=-StrafeSign; NextStrafeTime=Time+DrawHold(Skill); SideCommittedUntil=Time+.35f;
                if (RangeDirection==0) Lean=NextLean;
                Accept(Turn); return true;
            }
            NextStrafeTime=Time+.2f;
        }
        Accept(Preferred); return true;
    }

    if (SideBlockedSince<0.f) SideBlockedSince=Time;
    // The way toward or away from the enemy blocked, and the side clear on
    // its own: keep the side, at a strafe's speed. Changing side, as for a
    // side that's blocked, met the same blocked way the other side too, and
    // on dm3 bots closing on someone below a wall shuffled 30 units back
    // and forth at 90 a second, for seconds at a time.
    if (SideSpeed>0 && !Radial.IsNearlyZero())
    {
        const FVector Strafe=Right*StrafeSpeed*StrafeSign;
        bool bSafe=false;
        if (!Safe(Strafe,bSafe)) return false;
        if (bSafe) { SideBlockedSince=-1.f; Accept(Strafe); return true; }
    }
    // Reject unsafe input on its first frame. A transient obstruction can
    // briefly remove a component of movement, but cannot flip left/right
    // every frame. A persistent blockage earns a verified change of side.
    if (SideSpeed>0 && Time-SideBlockedSince>=.16f && Time>=SideCommittedUntil)
        for (const FVector& Opposite : {Radial-Side,-Side})
        {
            bool bSafe=false;
            if (!Safe(Opposite,bSafe)) return false;
            if (!bSafe) continue;
            StrafeSign=-StrafeSign; SideBlockedSince=-1.f;
            SideCommittedUntil=Time+.35f; NextStrafeTime=Time+DrawHold(Skill);
            Accept(Opposite); return true;
        }
    // Toward or away on its own goes at a strafe's speed. Holding range,
    // the radial is only the side's lean, a tenth of that or less, and a
    // bot by the wall of dm3's pool, both sides refused, backed off at 24
    // units a second for 24 seconds, every move taken and none of them a
    // move.
    const FVector Along=RangeDirection==0 && !Radial.IsNearlyZero() ? Radial.GetSafeNormal2D()*StrafeSpeed : Radial;
    for (const FVector& Fallback : {Side,Along})
    {
        if (Fallback.IsNearlyZero() || Fallback.Equals(Preferred,.01)) continue;
        bool bSafe=false;
        if (!Safe(Fallback,bSafe)) return false;
        if (!bSafe) continue;
        Accept(Fallback); return true;
    }
    if (RangeDirection!=0 || SideSpeed>0)
    {
        // None of those clear (a corridor too narrow to strafe in, the way
        // to the enemy over a drop: dm4's walk between the lava pits and its
        // ledges held bots still up to 8 seconds): any way that is, fanned
        // out from the one wanted, toward the side it's going first, then
        // the same up or down stairs, before standing.
        const FVector Want=(Preferred.IsNearlyZero() ? Toward : Preferred.GetSafeNormal2D());
        static constexpr double Fan[]={30,-30,60,-60,95,-95,135,-135,180};
        for (const bool bStairs : {false,true})
            for (const double Offset : Fan)
            {
                const double Yaw=FMath::DegreesToRadians(Offset*StrafeSign);
                const FVector Move=FVector(Want.X*FMath::Cos(Yaw)-Want.Y*FMath::Sin(Yaw),Want.X*FMath::Sin(Yaw)+Want.Y*FMath::Cos(Yaw),0)*StrafeSpeed;
                bool bSafe=false;
                if (!Safe(Move,bSafe,bStairs)) return false;
                if (bSafe) { Kept=Move; bKeptStairs=bStairs; KeptUntil=Time+DrawHold(Skill); Accept(Move); return true; }
            }
        ++BlockedMoves;
        // Releasing input alone leaves Quake momentum coasting toward the
        // rejected ledge. Apply opposing input, bounded below current speed.
        FQuakeCDefinition Field; uint32 Words[3]={}; float Values[3]={};
        if (!Server.GetProgram().FindField(TEXT("velocity"),Field) ||
            !Server.GetHost().ReadEntityField(Entity,Field.Offset,3,Words,Error)) return false;
        FMemory::Memcpy(Values,Words,sizeof(Values));
        const FVector Velocity(Values[0],Values[1],0);
        if (Velocity.ContainsNaN()) { Error=TEXT("Invalid combat braking velocity"); return false; }
        OutMove=-Velocity.GetSafeNormal2D()*FMath::Min(160.0,Velocity.Size2D()*.8);
    }
    return true;
}
