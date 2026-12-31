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
#include "QuakeBotWalkProbe.h"
#include "QuakeBotPickups.h"
#include "QuakeCPlayerWalk.h"
#include "QuakeBotWallSlide.h"
#include "QuakeCUserMove.h"
#include "QuakeCHullTrace.h"
#include "QuakeCServer.h"
#include "QuakeLevel.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#endif

namespace
{
    using FTraceFunction=TFunctionRef<bool(const FVector&,const FVector&,const FVector&,const FVector&,int32,FQuakeCTraceResult&,FString&)>;
    using FGroundFunction=TFunctionRef<bool(int32,bool&,FString&)>;
    using FContentsFunction=TFunction<bool(const FVector&,int32&,FString&)>;
    // Jump once, as a grounded runner crossing Takeoff on its line to the end.
    struct FJumpPlan { FVector Takeoff=FVector::ZeroVector; float FrameTime=1.f/72.f; };
    struct FStaticWorld : IQuakeCPlayerWalkWorld
    {
        explicit FStaticWorld(FTraceFunction InTrace,FGroundFunction InGround,TArray<TPair<FVector,FVector>>* InSweeps=nullptr) : Trace(InTrace),Ground(InGround),Sweeps(InSweeps) {}
        bool Sweep(const FQuakeCPlayerWalkState& State,const FVector& End,int32 MoveType,FQuakeCTraceResult& Out,FString& Error) override
        {
            if (!Trace(State.Origin,End,State.Mins,State.Maxs,MoveType,Out,Error)) return false;
            if (Sweeps)
            {
                if (Sweeps->Num()>=8192 || Out.EndPosition.ContainsNaN() || Out.EndPosition.GetAbsMax()>MAX_flt)
                { Error=TEXT("Invalid or excessive swim movement sweeps"); return false; }
                Sweeps->Emplace(State.Origin,Out.EndPosition);
            }
            return true;
        }
        bool Impact(FQuakeCPlayerWalkState&,int32,FString&) override { return true; }
        bool Relink(FQuakeCPlayerWalkState&,FString&) override { return true; }
        bool IsBsp(int32 HitEntity,bool& Out,FString& Error) override { return Ground(HitEntity,Out,Error); }
        FTraceFunction Trace;
        FGroundFunction Ground;
        TArray<TPair<FVector,FVector>>* Sweeps;
    };
    bool SimulateWithTraces(const FQuakeCHullTrace::FPlayerHull& Hull,FTraceFunction WorldTrace,FTraceFunction MoveTrace,FGroundFunction Ground,const FVector& Start,const FVector& End,bool& bArrived,FString& Error,FBox* OutBounds=nullptr,bool* OutLiquid=nullptr,const FContentsFunction* SwimContents=nullptr,FVector* OutLast=nullptr,int32 MaxFrames=288,TArray<FVector>* OutPath=nullptr,TArray<TPair<FVector,FVector>>* OutSweeps=nullptr,const FJumpPlan* Jump=nullptr,float ArrivalDistance=20.f,float ArrivalHeight=32.f,FQuakeBotWalkProbe::FArrivalMiss* OutMiss=nullptr,float EntrySpeed=0.f)
    {
        // Track the closest the run ever came, so a refusal can name the
        // clause that stopped it rather than only the distance left.
        double NearestSoFar=TNumericLimits<double>::Max();
    Error.Reset(); bArrived=false; if (OutLiquid) *OutLiquid=false;
    const FVector JumpDirection=Jump ? (End-Jump->Takeoff).GetSafeNormal2D() : FVector::ZeroVector;
    if (Jump && (Jump->Takeoff.ContainsNaN() || JumpDirection.IsNearlyZero())) { Error=TEXT("Invalid jump probe takeoff"); return false; }
    bool bJumped=false;
    if (Start.ContainsNaN() || End.ContainsNaN() || Start.GetAbsMax()>MAX_flt || End.GetAbsMax()>MAX_flt || MaxFrames<1 || MaxFrames>288 ||
        !FMath::IsFinite(ArrivalDistance) || !FMath::IsFinite(ArrivalHeight) || ArrivalDistance<=0.f || ArrivalDistance>20.f || ArrivalHeight<0.f || ArrivalHeight>32.f)
    { Error=TEXT("Invalid static walk probe coordinates"); return false; }
    bool bDrySwimGoal=false; int32 SwimGoalWater=0;
    if (SwimContents)
    {
        int32 Feet=0,Middle=0;
        if (!(*SwimContents)(End+FVector(0,0,-23),Feet,Error) || !(*SwimContents)(End+FVector(0,0,4),Middle,Error)) return false;
        if ((Feet!=-1 && Feet!=-3) || (Middle!=-1 && Middle!=-3)) return true;
        bDrySwimGoal=Feet==-1 && Middle==-1;
        SwimGoalWater=Feet==-3 ? (Middle==-3 ? 2 : 1) : 0;
    }
    // Walks use the 72 Hz host frame; a jump may be checked at a coarser one.
    const float Delta=Jump ? Jump->FrameTime : 1.f/72.f; constexpr int32 OnGround=512,WaterJump=2048;
    FQuakeCPlayerWalkState State; State.Origin=Start; State.Flags=OnGround; FBox Path(ForceInit); Path+=Start;
    State.Mins=Hull.Mins; State.Maxs=Hull.Maxs;
    if (EntrySpeed>0.f)
    {
        const FVector Along=(End-Start).GetSafeNormal2D();
        if (!Along.IsNearlyZero()) State.Velocity=Along*EntrySpeed;
    }
    if (OutPath) { OutPath->Reset(); OutPath->Add(Start); }
    if (OutSweeps) { OutSweeps->Reset(); OutSweeps->Emplace(Start,Start); }
    FVector RecoveryProgress=Start;
    FStaticWorld World(MoveTrace,Ground,OutSweeps);
    FVector WaterJumpDirection=FVector::ZeroVector; int32 WaterJumpUntil=0;
    FVector SlideWall=FVector::ZeroVector;
    for (int32 Frame=0; Frame<MaxFrames; ++Frame)
    {
        if (OutLast) *OutLast=State.Origin;
        // Short recovery probes never wait for movers or touches. Stop an
        // obviously stationary prediction early instead of repeating a wall
        // collision for the rest of the one-second budget.
        if (MaxFrames<288 && Frame>0 && Frame%18==0)
        {
            if (FVector::DistSquared(State.Origin,RecoveryProgress)<4.0) return true;
            RecoveryProgress=State.Origin;
        }
        // A swimmer wedged in a corner tries every way round it each frame,
        // up to fifty sweeps; one that has spent this many is going nowhere,
        // so it ends here, not arrived, inside the sweep cap.
        if (OutSweeps && OutSweeps->Num()>8192-64) return true;
        int32 WaterLevel=0;
        if (SwimContents)
        {
            int32 Feet=0,Middle=0;
            if (!(*SwimContents)(State.Origin+FVector(0,0,-23),Feet,Error) ||
                !(*SwimContents)(State.Origin+FVector(0,0,4),Middle,Error)) return false;
            if (Feet<-3 || Middle<-3) return true; // Do not predict through slime, lava or sky.
            if (Feet==-3) WaterLevel=Middle==-3 ? 2 : 1;
            if (OutLiquid) *OutLiquid |= WaterLevel>0;
        }
        else if (OutLiquid)
        {
            FQuakeCTraceResult Contents;
            const FVector Feet=State.Origin+FVector(0,0,-23);
            if (!WorldTrace(Feet,Feet,FVector::ZeroVector,FVector::ZeroVector,0,Contents,Error)) return false;
            if (Contents.bInWater)
            {
                WaterLevel=1; const FVector Middle=State.Origin+FVector(0,0,4);
                if (!WorldTrace(Middle,Middle,FVector::ZeroVector,FVector::ZeroVector,0,Contents,Error)) return false;
                if (Contents.bInWater) WaterLevel=2;
            }
            if (OutLiquid) *OutLiquid |= WaterLevel>0;
        }
        const FVector Direction=End-State.Origin;
        if (OutMiss)
        {
            const double Flat=FVector::Dist2D(State.Origin,End);
            if (Flat<NearestSoFar)
            {
                NearestSoFar=Flat;
                OutMiss->Distance=Flat; OutMiss->Height=FMath::Abs(Direction.Z);
                OutMiss->bGrounded=(State.Flags&OnGround)!=0;
            }
        }
        // A jump arrives only after it has been taken, on the destination's
        // floor; the follower requires the same eight-unit height match.
        // A water exit is not complete below its lip: get onto the requested
        // dry floor with the actual movement simulation before accepting it.
        const bool StrictGround=!Jump && !SwimContents && (ArrivalDistance<20.f || ArrivalHeight<32.f);
        if (OutMiss) { OutMiss->bStrictGround=StrictGround; ++OutMiss->Frames; }
        if (FVector::Dist2D(State.Origin,End)<=ArrivalDistance && FMath::Abs(Direction.Z)<=(Jump || bDrySwimGoal ? 8 : ArrivalHeight) &&
            (!StrictGround || (State.Flags&OnGround)) &&
            (!Jump || bJumped) && (!bDrySwimGoal || (WaterLevel==0 && (State.Flags&OnGround))) &&
            (!SwimContents || WaterLevel>=SwimGoalWater))
        {
            // An end more than a step above is reached only if the body could
            // go straight up to it from here: the height allowed is for a
            // point set a little over its floor, not for the floor under a
            // ledge. On what dm3's bots make, a walk from the corridor at
            // (128, -768) came to rest against the face of the stairs south
            // of it, 32 units under its end on them, and was admitted; bots
            // followed it into the face and stood there.
            bool bReach=Direction.Z<=18.0 || WaterLevel>0;
            if (!bReach)
            {
                FQuakeCTraceResult Up;
                if (!MoveTrace(State.Origin,End,State.Mins,State.Maxs,0,Up,Error)) return false;
                bReach=!Up.bStartSolid && !Up.bAllSolid && Up.Fraction>=1.f;
            }
            if (bReach)
            { bArrived=true; if (OutBounds) *OutBounds=FBox(Path.Min+FVector(-16,-16,-24),Path.Max+FVector(16,16,50)); return true; }
        }
        if (Jump && bJumped && State.Origin.Z<FMath::Min(Jump->Takeoff.Z,End.Z)-64.0) return true;
        const double Yaw=FMath::RadiansToDegrees(FMath::Atan2(Direction.Y,Direction.X));
        FQuakeCUserMoveInput Input; Input.Velocity=State.Velocity; Input.BodyAngles=Input.ViewAngles=FVector(0,Yaw,0);
        Input.ForwardMove=320; Input.bOnGround=(State.Flags&OnGround)!=0;
        if (Jump && !bJumped && FVector::DotProduct(State.Origin-Jump->Takeoff,JumpDirection)>=0.0)
        {
            // Stock PlayerJump adds 270 units/s before the engine's air move.
            if (!Input.bOnGround || FVector::DotProduct(State.Velocity,JumpDirection)<FQuakeCUserMove::RunSpeed()*(300.0/320.0)) return true;
            State.Velocity.Z+=270.0; State.Flags&=~OnGround; Input.Velocity=State.Velocity; Input.bOnGround=false; bJumped=true;
        }
        if (SwimContents)
        {
            Input.WaterLevel=WaterLevel; State.WaterLevel=WaterLevel;
            FQuakeBotWalkProbe::SwimMove(State.Origin,End,WaterLevel,bDrySwimGoal,Input.ForwardMove,Input.UpMove);
            // From under a roof, out to open water first; pressed into a
            // corner, up before on; as the swimmers go.
            if (bDrySwimGoal && WaterLevel>=2)
            {
                bool bRoofed=false,bOpening=false,bRiseFirst=false; FVector Opening;
                const auto Sweep=[&](const FVector& A,const FVector& B,FQuakeCTraceResult& Hit,FString& E) { return WorldTrace(A,B,State.Mins,State.Maxs,0,Hit,E); };
                if (!FQuakeBotWalkProbe::FindClimbOpening(Sweep,State.Origin,End,bRoofed,bOpening,Opening,bRiseFirst,Error)) return false;
                if (bOpening)
                {
                    const FVector Way=Opening-State.Origin;
                    Input.BodyAngles=Input.ViewAngles=FVector(0,FMath::RadiansToDegrees(FMath::Atan2(Way.Y,Way.X)),0); Input.ForwardMove=320;
                }
                else if (bRiseFirst) Input.ForwardMove=0;
            }
            // Approximate the stock QuakeC waist/eye traces that trigger a water exit,
            // along the way the swimmer faces.
            // The survey still checks candidate links with actual clients and QuakeC.
            if ((State.Flags&WaterJump) && (WaterLevel==0 || Frame>=WaterJumpUntil)) State.Flags &= ~WaterJump;
            if (!(State.Flags&WaterJump) && WaterLevel==2)
            {
                const double Facing=FMath::DegreesToRadians(Input.ViewAngles.Y);
                const FVector Forward(FMath::Cos(Facing),FMath::Sin(Facing),0);
                const FVector Waist=State.Origin+FVector(0,0,8), Eye=State.Origin+FVector(0,0,32);
                FQuakeCTraceResult Low,High;
                if (!MoveTrace(Waist,Waist+Forward*24,FVector::ZeroVector,FVector::ZeroVector,1,Low,Error)) return false;
                if (Low.Fraction<1.f)
                {
                    if (!MoveTrace(Eye,Eye+Forward*24,FVector::ZeroVector,FVector::ZeroVector,1,High,Error)) return false;
                    if (High.Fraction==1.f && !High.bStartSolid && !High.bAllSolid)
                    { State.Flags |= WaterJump; WaterJumpDirection=Low.PlaneNormal*-50; State.Velocity.Z=225; WaterJumpUntil=Frame+144; }
                }
            }
        }
        const double Speed=FVector2D(State.Velocity.X,State.Velocity.Y).Size();
        if (Input.bOnGround && Speed>0)
        {
            const FVector Edge=State.Origin+FVector(State.Velocity.X/Speed*16,State.Velocity.Y/Speed*16,State.Mins.Z);
            FQuakeCTraceResult Floor;
            if (!WorldTrace(Edge,Edge-FVector(0,0,34),FVector::ZeroVector,FVector::ZeroVector,0,Floor,Error)) return false;
            Input.bEdgeDrop=Floor.Fraction==1.f;
        }
        FQuakeCUserMoveConfig Config; Config.FrameTime=Delta; FVector Velocity;
        if (State.Flags&WaterJump)
        { State.Velocity.X=WaterJumpDirection.X; State.Velocity.Y=WaterJumpDirection.Y; }
        else
        { if (!FQuakeCUserMove::Accelerate(Input,Config,Velocity,Error)) return false; State.Velocity=Velocity; }
        if ((!SwimContents || WaterLevel<2) && !(State.Flags&WaterJump)) State.Velocity.Z-=800.0*Delta;
        // Wall friction goes by where the walker faces: where it steers, except
        // that a bot pressed against a wall looks along it (FQuakeBotWallSlide).
        State.ViewAngles=Input.ViewAngles;
        if (!SlideWall.IsZero() && !SwimContents)
            State.ViewAngles.Y=FQuakeBotWallSlide::Clear(Input.ViewAngles.Y,SlideWall,Direction);
        if (!FQuakeCPlayerWalk::WalkMove(State,Delta,false,World,Error,&SlideWall)) return false;
        Path+=State.Origin;
        if (OutPath) OutPath->Add(State.Origin);
    }
    return true;
    }
}

void FQuakeBotWalkProbe::SwimMove(const FVector& Origin,const FVector& Target,int32 WaterLevel,bool bDryTarget,float& Forward,float& Up)
{
    Forward=320.f; Up=0.f;
    if (WaterLevel<2) return;
    const double Height=Target.Z-Origin.Z;
    if (bDryTarget && Height>0.0)
    {
        // Held without the dead band below: coming up into one from beneath
        // would stop the waist anywhere up to the lip, where the jump misses.
        const double Rise=Height-ClimbHold;
        Up=static_cast<float>(FMath::Clamp(Rise*6.0,-200.0,200.0));
        if (Rise>24.0 && FVector::Dist2D(Origin,Target)<=96.0) Forward=0.f;
        return;
    }
    if (FMath::Abs(Height)>12.0) Up=static_cast<float>(FMath::Clamp(Height*6.0,-200.0,200.0));
}

bool FQuakeBotWalkProbe::FindClimbOpening(FHullSweep Sweep,const FVector& Origin,const FVector& Target,bool& bRoofed,bool& bOpening,FVector& Opening,bool& bRiseFirst,FString& Error)
{
    bRoofed=bOpening=bRiseFirst=false;
    if (Target.Z<=Origin.Z+1.0 || FVector::Dist2D(Origin,Target)>ClimbReach) return true;
    const auto Rises=[&](const FVector& From,bool& bClear) {
        FQuakeCTraceResult Up;
        if (!Sweep(From,FVector(From.X,From.Y,Target.Z),Up,Error)) return false;
        bClear=!Up.bStartSolid && !Up.bAllSolid && Up.Fraction>=1.f;
        return true;
    };
    bool bClear=false;
    if (!Rises(Origin,bClear)) return false;
    FVector Toward=(Target-Origin).GetSafeNormal2D();
    if (Toward.IsNearlyZero()) Toward=FVector(1,0,0);
    if (bClear)
    {
        // Pressed into a corner short of the lip, rise first. Pushed into two
        // walls that aren't square, the engine slides the swimmer along their
        // crease by a direction it doesn't normalise, so each frame keeps
        // only part of the rise (a 39 degree corner, about 0.4): on dm3, by
        // the walkway's edge at (1830, -112, -219), bots rose 4 units in 2.5
        // seconds before the jump out took them.
        if (Origin.Z>=Target.Z-ClimbHold-2.0) return true;
        FQuakeCTraceResult Front;
        if (!Sweep(Origin,Origin+Toward*4.0,Front,Error)) return false;
        if (Front.bStartSolid || Front.bAllSolid || Front.Fraction>=1.f) return true;
        FVector Slide=Toward-Front.PlaneNormal*FVector::DotProduct(Toward,Front.PlaneNormal); Slide.Z=0.0;
        if (Slide.Size()<.05) return true;
        FQuakeCTraceResult Along;
        if (!Sweep(Front.EndPosition,Front.EndPosition+Slide.GetSafeNormal()*4.0,Along,Error)) return false;
        bRiseFirst=!Along.bStartSolid && !Along.bAllSolid && Along.Fraction<1.f &&
            FVector::DotProduct(Along.PlaneNormal,Front.PlaneNormal)<.99;
        return true;
    }
    bRoofed=true;
    // Nearest first, then nearest the way to Target: on dm3, out from under
    // the arch over the channel at (1424, 681, -336), where bots were held
    // against the channel's walls up to 3.5 seconds, and from under the
    // walkway lying on the big pool at (1088, 0, -193).
    static constexpr double Turns[]={0,45,-45,90,-90,135,-135,180};
    for (const double Reach : {40.0,80.0})
        for (const double Turn : Turns)
        {
            const double R=FMath::DegreesToRadians(Turn);
            const FVector Way(Toward.X*FMath::Cos(R)-Toward.Y*FMath::Sin(R),Toward.X*FMath::Sin(R)+Toward.Y*FMath::Cos(R),0);
            const FVector Point=Origin+Way*Reach;
            FQuakeCTraceResult Across;
            if (!Sweep(Origin,Point,Across,Error)) return false;
            if (Across.bStartSolid || Across.bAllSolid || Across.Fraction<1.f) continue;
            if (!Rises(Point,bClear)) return false;
            if (bClear) { bOpening=true; Opening=Point; return true; }
        }
    return true;
}

bool FQuakeBotWalkProbe::SimulateSwim(const FQuakeCHullTrace& Trace,const FVector& Start,const FVector& End,bool& bArrived,bool& bSawWater,FBox& OutBounds,FString& Error,int32 Entity,FVector* OutLast,int32 MaxFrames,TArray<FVector>* OutPath,TArray<TPair<FVector,FVector>>* OutSweeps)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(QuakeNavSwimPrediction);
    auto World=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Move=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32 Type,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceEntityHull(A,B,Mins,Maxs,Type,Entity,Hit,E);
    };
    auto Ground=[&](int32 Hit,bool& Out,FString& E) {
        if (Entity>0) return Trace.IsBspEntity(Hit,Out,E);
        Out=Hit==0; return true;
    };
    FContentsFunction Contents=[&](const FVector& Position,int32& Value,FString& E) { return Trace.PointContents(Position,Value,E); };
    return SimulateWithTraces(Trace.StandingHull(),World,Move,Ground,Start,End,bArrived,Error,&OutBounds,&bSawWater,&Contents,OutLast,MaxFrames,OutPath,OutSweeps);
}

bool FQuakeBotWalkProbe::PredictSwim(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FVector& Start,const FVector& End,FSwimPrediction& Out,bool& bPredicted,FString& Error,int32 MaxFrames)
{
    Out=FSwimPrediction(); bPredicted=false;
    if (!Trace.IsOwnedBy(Server) || !Trace.GetLevel() || Entity<=0 || !Server.GetHost().IsAlive(Entity))
    { Error=TEXT("Invalid swim prediction world or client"); return false; }
    FQuakeCTraceResult StartHull;
    const auto [Mins,Maxs]=Trace.StandingHull();
    if (!Trace.TraceWorldHull(Start,Start,Mins,Maxs,StartHull,Error)) return false;
    if (StartHull.bStartSolid || StartHull.bAllSolid) return true;
    bool bArrived=false,bWater=false; FSwimPrediction Candidate;
    if (!SimulateSwim(Trace,Start,End,bArrived,bWater,Candidate.Bounds,Error,Entity,nullptr,MaxFrames,&Candidate.Path,&Candidate.Sweeps)) return false;
    if (!bArrived || !bWater) return true;
    for (const auto& Sweep : Candidate.Sweeps)
    {
        Candidate.Bounds+=Sweep.Key+FVector(-16,-16,-24); Candidate.Bounds+=Sweep.Key+FVector(16,16,50);
        Candidate.Bounds+=Sweep.Value+FVector(-16,-16,-24); Candidate.Bounds+=Sweep.Value+FVector(16,16,50);
    }
    Candidate.Trace=&Trace; Candidate.Server=&Server; Candidate.World=Trace.GetLevel(); Candidate.Entity=Entity;
    Candidate.Generation=Server.GetHost().GetEntityGeneration(Entity); Candidate.WorldRevision=Trace.GetWorldRevision();
    if (!Candidate.Generation || !Candidate.WorldRevision || !Candidate.World.IsValid()) { Error=TEXT("Swim prediction client or world changed"); return false; }
    Out=MoveTemp(Candidate); bPredicted=true; return true;
}

bool FQuakeBotWalkProbe::IsSwimPathClear(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
    const FSwimPrediction& Prediction,bool& bClear,FString& Error)
{
    Error.Reset(); bClear=false;
    const auto& Path=Prediction.Path; const FBox& Bounds=Prediction.Bounds;
    if (Prediction.Server!=&Server || Prediction.Trace!=&Trace || !Trace.IsOwnedBy(Server) ||
        !Prediction.World.IsValid() || Prediction.World.Get()!=Trace.GetLevel() || Prediction.WorldRevision!=Trace.GetWorldRevision() || Prediction.Entity!=Entity ||
        Entity<=0 || !Server.GetHost().IsAlive(Entity) || Prediction.Generation!=Server.GetHost().GetEntityGeneration(Entity) ||
        Path.IsEmpty() || Path.Num()>289 || Prediction.Sweeps.IsEmpty() || Prediction.Sweeps.Num()>8192 || !Bounds.IsValid ||
        Bounds.Min.ContainsNaN() || Bounds.Max.ContainsNaN() || Bounds.Min.GetAbsMax()>MAX_flt || Bounds.Max.GetAbsMax()>MAX_flt ||
        Bounds.Min.X>Bounds.Max.X || Bounds.Min.Y>Bounds.Max.Y || Bounds.Min.Z>Bounds.Max.Z)
    { Error=TEXT("Invalid sampled swim path or client"); return false; }
    const FVector Mins(-16,-16,-24),Maxs(16,16,32);
    for (int32 I=0; I<Path.Num(); ++I)
    {
        const FVector& Point=Path[I];
        if (Point.ContainsNaN() || Point.GetAbsMax()>MAX_flt || !Bounds.IsInsideOrOn(Point+Mins) || !Bounds.IsInsideOrOn(Point+Maxs) ||
            (I>0 && FVector::DistSquared(Point,Path[I-1])>64.0*64.0))
        { Error=TEXT("Invalid sampled swim point or bounds"); return false; }
    }
    for (const auto& Sweep : Prediction.Sweeps)
        if (Sweep.Key.ContainsNaN() || Sweep.Value.ContainsNaN() || Sweep.Key.GetAbsMax()>MAX_flt || Sweep.Value.GetAbsMax()>MAX_flt ||
            !Bounds.IsInsideOrOn(Sweep.Key+Mins) || !Bounds.IsInsideOrOn(Sweep.Key+Maxs) ||
            !Bounds.IsInsideOrOn(Sweep.Value+Mins) || !Bounds.IsInsideOrOn(Sweep.Value+Maxs))
        { Error=TEXT("Invalid sampled swim sweep or bounds"); return false; }
    TArray<FBox> Triggers,Solids;
    if (!CaptureUnsafeTriggerBounds(Server,Triggers,Error) || !Trace.CaptureSolidBounds(Entity,Solids,Error)) return false;
    const FBox Broad=Bounds.ExpandBy(8);
    Solids.RemoveAll([&](const FBox& Box) { return !Broad.Intersect(Box); });
    Triggers.RemoveAll([&](const FBox& Box) { return !Broad.Intersect(Box); });
    for (const auto& Sweep : Prediction.Sweeps)
    {
        // These are the predictor's actual movement substeps, including its
        // conservative trial sweeps. The endpoints alone can miss a slide or
        // step; static collision was checked during those original sweeps.
        FBox Segment(ForceInit);
        Segment+=Sweep.Key+Mins-FVector(8,8,8); Segment+=Sweep.Key+Maxs+FVector(8,8,8);
        Segment+=Sweep.Value+Mins-FVector(8,8,8); Segment+=Sweep.Value+Maxs+FVector(8,8,8);
        for (const FBox& Solid : Solids) if (Segment.Intersect(Solid)) return true;
        for (const FBox& Trigger : Triggers) if (Segment.Intersect(Trigger)) return true;
    }
    bClear=true; return true;
}

bool FQuakeBotWalkProbe::SimulateSwim(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& End,bool& bArrived,bool& bSawWater,FBox& OutBounds,FString& Error,FVector* OutLast)
{
    auto World=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Ground=[](int32 Hit,bool& Out,FString&) { Out=Hit==0; return true; };
    FContentsFunction Contents=[&](const FVector& Position,int32& Value,FString& E) { return Trace.PointContents(Position,Value,E); };
    return SimulateWithTraces({},World,World,Ground,Start,End,bArrived,Error,&OutBounds,&bSawWater,&Contents,OutLast);
}

bool FQuakeBotWalkProbe::Simulate(const FQuakeCHullTrace& Trace,const FVector& Start,const FVector& End,bool& bArrived,FString& Error,int32 Entity,FBox* OutBounds,bool* OutLiquid,int32 MaxFrames,TArray<FVector>* OutPath,float ArrivalDistance,float ArrivalHeight,FArrivalMiss* OutMiss,float EntrySpeed)
{
    auto World=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Move=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32 Type,FQuakeCTraceResult& Hit,FString& E) {
        return Entity>0 ? Trace.TraceEntityHull(A,B,Mins,Maxs,Type,Entity,Hit,E) : Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Ground=[&](int32 Hit,bool& Out,FString& E) {
        if (Entity>0) return Trace.IsBspEntity(Hit,Out,E);
        Out=Hit==0; return true;
    };
    return SimulateWithTraces(Trace.StandingHull(),World,Move,Ground,Start,End,bArrived,Error,OutBounds,OutLiquid,nullptr,nullptr,MaxFrames,OutPath,nullptr,nullptr,ArrivalDistance,ArrivalHeight,OutMiss,EntrySpeed);
}

bool FQuakeBotWalkProbe::SimulateJump(const FQuakeCHullTrace& Trace,const FVector& Start,const FVector& Takeoff,const FVector& End,bool& bArrived,FString& Error,int32 Entity,FBox* OutBounds,bool* OutLiquid,TArray<FVector>* OutPath,float FrameTime)
{
    auto World=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Move=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32 Type,FQuakeCTraceResult& Hit,FString& E) {
        return Entity>0 ? Trace.TraceEntityHull(A,B,Mins,Maxs,Type,Entity,Hit,E) : Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Ground=[&](int32 Hit,bool& Out,FString& E) {
        if (Entity>0) return Trace.IsBspEntity(Hit,Out,E);
        Out=Hit==0; return true;
    };
    if (!(FrameTime>=1.f/240.f && FrameTime<=.1f)) { Error=TEXT("Invalid jump probe frame time"); return false; }
    const FJumpPlan Jump{Takeoff,FrameTime};
    return SimulateWithTraces(Trace.StandingHull(),World,Move,Ground,Start,End,bArrived,Error,OutBounds,OutLiquid,nullptr,nullptr,288,OutPath,nullptr,&Jump);
}

bool FQuakeBotWalkProbe::SimulateJump(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& Takeoff,const FVector& End,bool& bArrived,FString& Error,FBox* OutBounds,bool* OutLiquid,float FrameTime)
{
    auto World=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Ground=[](int32 Hit,bool& Out,FString&) { Out=Hit==0; return true; };
    if (!(FrameTime>=1.f/240.f && FrameTime<=.1f)) { Error=TEXT("Invalid jump probe frame time"); return false; }
    const FJumpPlan Jump{Takeoff,FrameTime};
    // A second to run up and two to fall: one that hasn't landed there by then won't.
    return SimulateWithTraces({},World,World,Ground,Start,End,bArrived,Error,OutBounds,OutLiquid,nullptr,nullptr,FMath::CeilToInt(3.f/FrameTime),nullptr,nullptr,&Jump);
}

bool FQuakeBotWalkProbe::Simulate(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& End,bool& bArrived,FString& Error,bool* OutLiquid,FBox* OutBounds)
{
    auto World=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceWorldHull(A,B,Mins,Maxs,Hit,E);
    };
    auto Ground=[](int32 Hit,bool& Out,FString&) { Out=Hit==0; return true; };
    return SimulateWithTraces({},World,World,Ground,Start,End,bArrived,Error,OutBounds,OutLiquid);
}

bool FQuakeBotWalkProbe::SimulateSettled(const FQuakeCHullTrace::FStaticSnapshot& Trace,const FVector& Start,const FVector& End,bool& bArrived,FString& Error,bool* OutLiquid,FBox* OutBounds)
{
    bool bLiquid=false;
    if (!Simulate(Trace,Start,End,bArrived,Error,&bLiquid,OutBounds)) return false;
    if (OutLiquid) *OutLiquid=bLiquid;
    // A walk that only just clears a corner from the start's very spot
    // presses into it from a unit or two to the side, and goes nowhere.
    const FVector Side=FVector(Start.Y-End.Y,End.X-Start.X,0).GetSafeNormal()*4.0;
    if (!bArrived || bLiquid || Side.IsZero()) return true;
    // Nor can a bot settle at a start on the lip of a step or a ledge: a
    // unit or two off it, the floor is lower than settling allows, and
    // from there the walk is never begun.
    for (int32 Step=0; Step<8; ++Step)
    {
        const double Angle=Step*UE_PI/4.0;
        const FVector Offset(FMath::Cos(Angle)*4.0,FMath::Sin(Angle)*4.0,0);
        FQuakeCTraceResult Down;
        if (!Trace.TraceWorldHull(Start+Offset,Start+Offset-FVector(0,0,9),FVector(-16,-16,-24),FVector(16,16,32),Down,Error)) return false;
        if (Down.bStartSolid || Down.bAllSolid) continue;
        if (Down.Fraction>=1.f) { bArrived=false; return true; }
    }
    for (const FVector& Offset : {Side,-Side})
    {
        // A spot the hull can't stand in is one no bot settles at.
        FQuakeCTraceResult Here;
        if (!Trace.TraceWorldHull(Start+Offset,Start+Offset,FVector(-16,-16,-24),FVector(16,16,32),Here,Error)) return false;
        if (Here.bStartSolid || Here.bAllSolid) continue;
        bool bSide=false,bSideLiquid=false; FBox Bounds(ForceInit);
        if (!Simulate(Trace,Start+Offset,End,bSide,Error,&bSideLiquid,&Bounds)) return false;
        if (!bSide || bSideLiquid || !Bounds.IsValid) { bArrived=false; return true; }
        if (OutBounds) *OutBounds+=Bounds;
    }
    return true;
}

bool FQuakeBotWalkProbe::SimulateOnBrush(const FQuakeCHullTrace::FStaticSnapshot& Trace,int32 ModelIndex,const FVector& BrushOrigin,
    const FVector& Start,const FVector& End,bool& bArrived,FString& Error,bool* OutLiquid,FBox* OutBounds,FVector* OutLast)
{
    auto Combined=[&](const FVector& A,const FVector& B,const FVector& Mins,const FVector& Maxs,int32,FQuakeCTraceResult& Hit,FString& E) {
        return Trace.TraceWorldAndModelHull(ModelIndex,BrushOrigin,A,B,Mins,Maxs,Hit,E);
    };
    auto Ground=[](int32 Hit,bool& Out,FString&) { Out=Hit==0 || Hit==1; return true; };
    return SimulateWithTraces({},Combined,Combined,Ground,Start,End,bArrived,Error,OutBounds,OutLiquid,nullptr,OutLast);
}

bool FQuakeBotWalkProbe::CaptureUnsafeTriggerBounds(FQuakeCServer& Server,TArray<FBox>& Out,FString& Error,TArray<int32>* OutEntities,bool bLastingOnly,
    const TSet<int32>* Excused,const FTriggerClassifier* Classify)
{
    Error.Reset(); TArray<FBox> Bounds; TArray<int32> Entities;
    auto& Host=Server.GetHost(); const auto& Program=Server.GetProgram(); FQuakeCDefinition Class,Solid,Touch,Min,Max;
    if (!Program.FindField(TEXT("classname"),Class) || !Program.FindField(TEXT("solid"),Solid) ||
        !Program.FindField(TEXT("touch"),Touch) || !Program.FindField(TEXT("absmin"),Min) || !Program.FindField(TEXT("absmax"),Max))
    { Error=TEXT("Trigger fields unavailable"); return false; }
    FQuakeCDefinition MoveTarget; int32 GuardFieldGlobal=INDEX_NONE;
    const int32 PathTouch=Program.FindFunction(TEXT("t_movetarget")); uint32 GuardFieldValue=0;
    const int32 BackpackTouch=Program.FindFunction(TEXT("BackpackTouch"));
    const int32 NullTouch=Program.FindFunction(TEXT("SUB_Null"));
    bool bGuardedPathTouch=PathTouch>0 && Program.FindField(TEXT("movetarget"),MoveTarget) &&
        Program.GetOtherEntityGuardFieldGlobal(PathTouch,GuardFieldGlobal) &&
        Server.GetRuntime().GetWord(GuardFieldGlobal,GuardFieldValue) && GuardFieldValue==MoveTarget.Offset;
#if WITH_DEV_AUTOMATION_TESTS
    if (FParse::Param(FCommandLine::Get(),TEXT("QuakeNavNoPathGuard"))) bGuardedPathTouch=false;
#endif
    for (int32 E=Server.GetMaxClients()+1; E<Host.GetEntityCount(); ++E)
    {
        if (!Host.IsAlive(E)) continue;
        uint32 NameWord=0,SolidWord=0,TouchWord=0,W[3]; float Solidity=0,V[3];
        if (!Host.ReadEntityField(E,Class.Offset,1,&NameWord,Error) || !Host.ReadEntityField(E,Solid.Offset,1,&SolidWord,Error) ||
            !Host.ReadEntityField(E,Touch.Offset,1,&TouchWord,Error)) return false;
        if (NameWord>MAX_int32) { Error=TEXT("Invalid trigger class"); return false; }
        FMemory::Memcpy(&Solidity,&SolidWord,sizeof(Solidity));
        if (!FMath::IsFinite(Solidity)) { Error=TEXT("Invalid trigger solidity"); return false; }
        // Relinking invokes trigger touches only for SOLID_TRIGGER with a
        // nonzero callback. A later reactivation is observed on the next scan.
        if (Solidity!=1.f || TouchWord==0) continue;
        // Judged as it's met, pickups too, when the caller captures which
        // triggers a walk may cross along with these bounds.
        bool bExcused=false;
        if (Classify && !(*Classify)(E,bExcused,Error)) return false;
        const FString Name=Server.GetRuntime().GetString(static_cast<int32>(NameWord));
        // Stock dropped backpacks have no item classname. Use the same
        // positive callback identity as pickup selection so the navigator
        // can actually approach them while unknown triggers stay excluded.
        const bool bPickup=FQuakeBotPickups::IsPickup(Name) ||
            (BackpackTouch>0 && TouchWord==static_cast<uint32>(BackpackTouch));
        if (bPickup) continue;
        // A trigger the caller has already judged safe to cross: crossing one
        // is how a player opens a stock door or trips a secret.
        if (bExcused || (Excused && Excused->Contains(E))) continue;
        // A spent stock one-shot keeps its bounds until its removal think.
        if (NullTouch>0 && TouchWord==static_cast<uint32>(NullTouch)) continue;
        // A spawn or teleport teledeath removes itself after 0.2 seconds.
        if (bLastingOnly && TouchWord==static_cast<uint32>(Program.FindFunction(TEXT("tdeath_touch")))) continue;
        if (bGuardedPathTouch && Name==TEXT("path_corner") && TouchWord==static_cast<uint32>(PathTouch))
        {
            bool bAnyClientTargets=false;
            for (int32 Client=1; Client<=Server.GetMaxClients(); ++Client)
            {
                if (!Host.IsAlive(Client)) continue;
                uint32 Target=0; if (!Host.ReadEntityField(Client,MoveTarget.Offset,1,&Target,Error)) return false;
                if (Target==static_cast<uint32>(E)) { bAnyClientTargets=true; break; }
            }
            // The verified first instructions return before any side effects
            // unless the touching client's movetarget is this exact entity.
            if (!bAnyClientTargets) continue;
        }
        if (!Host.ReadEntityField(E,Min.Offset,3,W,Error)) return false;
        FMemory::Memcpy(V,W,sizeof(V)); const FVector A(V[0],V[1],V[2]);
        if (!Host.ReadEntityField(E,Max.Offset,3,W,Error)) return false;
        FMemory::Memcpy(V,W,sizeof(V)); const FVector B(V[0],V[1],V[2]);
        if (A.ContainsNaN() || B.ContainsNaN() || A.X>B.X || A.Y>B.Y || A.Z>B.Z) { Error=TEXT("Invalid trigger entity bounds"); return false; }
        Bounds.Add(FBox(A,B)); Entities.Add(E);
    }
    Out=MoveTemp(Bounds); if (OutEntities) *OutEntities=MoveTemp(Entities);
    return true;
}

bool FQuakeBotWalkProbe::HasNearbyTrigger(FQuakeCServer& Server,const FVector& Start,const FVector& End,bool& bFound,FString& Error,bool bLastingOnly,
    const TSet<int32>* Excused,bool bFromHere)
{
    const FVector Points[2]={Start,End}; return HasTriggerAlongPath(Server,Points,bFound,Error,bLastingOnly,Excused,bFromHere);
}

bool FQuakeBotWalkProbe::ApproachesTrigger(const FBox& Trigger,TConstArrayView<FVector> Path)
{
    if (Path.IsEmpty()) return false;
    // A player sets a trigger off when their boxes meet, so what counts is
    // how far the trigger is: a walk along its side keeps that, one away
    // from it adds to it. Inside one, setting it off already, it's how deep
    // (to its nearest side, as less than nothing): every way from inside
    // counted as into it, and on e2m6 bots in the field QuakeC puts 60 units
    // round a door stood up to 36 seconds, where any way out would do. Each
    // leg is checked every 8 units, as one can pass a corner nearer than
    // either of its ends.
    auto Distance=[&](const FVector& Point) {
        if (!Trigger.IsInsideOrOn(Point)) return FMath::Sqrt(Trigger.ComputeSquaredDistanceToPoint(Point));
        const FVector Depth=FVector::Min(Point-Trigger.Min,Trigger.Max-Point);
        return -FMath::Min3(Depth.X,Depth.Y,Depth.Z);
    };
    const double Start=Distance(Path[0])-1.0;
    for (int32 I=1; I<Path.Num(); ++I)
    {
        const int32 Steps=FMath::Max(1,FMath::CeilToInt(FVector::Dist(Path[I-1],Path[I])/8.0));
        for (int32 Step=1; Step<=Steps; ++Step)
            if (Distance(FMath::Lerp(Path[I-1],Path[I],double(Step)/Steps))<Start) return true;
    }
    return false;
}

bool FQuakeBotWalkProbe::HasTriggerAlongPath(FQuakeCServer& Server,TConstArrayView<FVector> Points,bool& bFound,FString& Error,bool bLastingOnly,
    const TSet<int32>* Excused,bool bFromHere)
{
    Error.Reset(); bFound=false;
    if (Points.IsEmpty()) { Error=TEXT("Empty trigger probe path"); return false; }
    for (const FVector& Point : Points) if (Point.ContainsNaN() || Point.GetAbsMax()>MAX_flt)
    { Error=TEXT("Invalid trigger probe coordinates"); return false; }
    const FVector Lower(-24,-24,-32),Upper(24,24,50);
    FBox WholePath(ForceInit); for (const FVector& Point : Points) { WholePath+=Point+Lower; WholePath+=Point+Upper; }
    TArray<FBox> Triggers; if (!CaptureUnsafeTriggerBounds(Server,Triggers,Error,nullptr,bLastingOnly,Excused)) return false;
    for (const FBox& Trigger : Triggers)
    {
        if (!WholePath.Intersect(Trigger)) continue;
        if (bFromHere && TriggerMargin(Points[0]).Intersect(Trigger))
        {
            if (ApproachesTrigger(Trigger,Points)) { bFound=true; return true; }
            continue;
        }
        for (int32 I=0; I<Points.Num(); ++I)
        {
            FBox Segment(ForceInit); Segment+=Points[I]+Lower; Segment+=Points[I]+Upper;
            if (I>0) { Segment+=Points[I-1]+Lower; Segment+=Points[I-1]+Upper; }
            if (Segment.Intersect(Trigger)) { bFound=true; return true; }
        }
    }
    return true;
}
