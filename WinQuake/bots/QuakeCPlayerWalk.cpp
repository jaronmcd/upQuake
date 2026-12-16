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
#include "QuakeCPlayerWalk.h"
#include "QuakeCContactMotion.h"
#include "QuakeCMotionEdicts.h"
#include "QuakeCHullTrace.h"

namespace QuakePlayerWalk
{
    using QuakeCMotion::OnGround;
    constexpr int32 WaterJump = 2048;
    constexpr int32 Walking = 3;
    constexpr int32 SolidBsp = 4;
    using QuakeCContactMotion::StepHeight;
    constexpr EQuakeCSlideBlock Enclosed = EQuakeCSlideBlock::Floor | EQuakeCSlideBlock::Wall;
    constexpr EQuakeCSlideBlock Cornered = Enclosed | EQuakeCSlideBlock::DeadStop;
    bool ValidVector(const FVector& V) { return !V.ContainsNaN() && V.GetAbsMax() <= MAX_flt; }
    bool ValidState(const FQuakeCPlayerWalkState& S)
    {
        return S.Entity > 0 && ValidVector(S.Origin) && ValidVector(S.Velocity) && ValidVector(S.Mins) &&
            ValidVector(S.Maxs) && ValidVector(S.ViewAngles) && S.Mins.X <= S.Maxs.X && S.Mins.Y <= S.Maxs.Y && S.Mins.Z <= S.Maxs.Z;
    }
    bool Trace(IQuakeCPlayerWalkWorld& World, const FQuakeCPlayerWalkState& State, const FVector& End,
        int32 MoveType, FQuakeCTraceResult& Out, FString& Error)
    {
        if (!ValidVector(End)) { Error = TEXT("Quake player movement exceeds supported coordinates"); return false; }
        if (!World.Sweep(State, End, MoveType, Out, Error)) return false;
        if (!FMath::IsFinite(Out.Fraction) || Out.Fraction < 0.f || Out.Fraction > 1.f ||
            !ValidVector(Out.EndPosition) || !ValidVector(Out.PlaneNormal) || Out.HitEntity < 0 ||
            (Out.Fraction < 1.f && !Out.bAllSolid && Out.PlaneNormal.IsNearlyZero()))
        { Error = TEXT("Invalid Quake player movement trace"); return false; }
        return true;
    }
    bool Push(FQuakeCPlayerWalkState& State, const FVector& Delta, IQuakeCPlayerWalkWorld& World,
        FQuakeCTraceResult& Out, FString& Error)
    {
        const int32 Type = QuakeCMotion::TraceMode(State.MoveType, State.Solid);
        if (!Trace(World, State, State.Origin + Delta, Type, Out, Error)) return false;
        State.Origin = Out.EndPosition;
        if (!World.Relink(State, Error)) return false;
        if (!ValidState(State)) { Error=TEXT("Quake player relink produced invalid state"); return false; }
        if (!State.bAlive) return true;
        if (Out.Fraction < 1.f || Out.bStartSolid || Out.bAllSolid)
        {
            if (World.IsContactCurrent(Out.HitEntity) && !World.Impact(State, Out.HitEntity, Error)) return false;
            if (!World.IsContactCurrent(Out.HitEntity)) Out.PlaneNormal = FVector::ZeroVector;
        }
        if (!ValidState(State)) { Error=TEXT("Quake player impact produced invalid state"); return false; }
        return true;
    }
    void ApplyWallFriction(FQuakeCPlayerWalkState& State, const FVector& Normal)
    {
        const FVector Forward = FRotator(-State.ViewAngles.X, State.ViewAngles.Y, 0.0).Vector();
        const double Friction = FVector::DotProduct(Normal, Forward) + .5;
        if (Friction < 0.0)
        {
            const FVector AlongWall = FVector::VectorPlaneProject(State.Velocity, Normal) * (1.0 + Friction);
            State.Velocity.X = AlongWall.X;
            State.Velocity.Y = AlongWall.Y;
        }
    }

    bool NudgePastCorner(FQuakeCPlayerWalkState& State, const FVector& StepVelocity,
        IQuakeCPlayerWalkWorld& World, EQuakeCSlideBlock& Blocked, FQuakeCTraceResult& WallContact, FString& Error)
    {
        const FVector Corner = State.Origin;
        const FVector Offsets[] = {
            FVector(2, 0, 0), FVector(0, 2, 0), FVector(-2, 0, 0), FVector(0, -2, 0),
            FVector(2, 2, 0), FVector(-2, 2, 0), FVector(2, -2, 0), FVector(-2, -2, 0)
        };
        for (const FVector& Offset : Offsets)
        {
            FQuakeCTraceResult Hit;
            if (!Push(State, Offset, World, Hit, Error)) return false;
            if (!State.bAlive) return true;

            State.Velocity = StepVelocity;
            if (!FQuakeCPlayerWalk::SlideMove(State, .1f, World, Blocked, &WallContact, Error)) return false;
            if (!State.bAlive) return true;
            const FVector Displacement = State.Origin - Corner;
            if (FMath::Max(FMath::Abs(Displacement.X), FMath::Abs(Displacement.Y)) > 4.0) return true;
            State.Origin = Corner;
        }
        State.Velocity = FVector::ZeroVector;
        Blocked = Cornered;
        return true;
    }
}

bool FQuakeCPlayerTraceWalkWorld::Sweep(const FQuakeCPlayerWalkState& State, const FVector& End, int32 MoveType,
    FQuakeCTraceResult& Out, FString& Error)
{
    if (!Trace.TraceEntityHull(State.Origin, End, State.Mins, State.Maxs, MoveType, State.Entity, Out, Error)) return false;
    LastTarget = Out.HitEntity;
    LastTargetGeneration = Host.GetEntityGeneration(LastTarget);
    return true;
}
bool FQuakeCPlayerTraceWalkWorld::IsContactCurrent(int32 Entity) const
{
    return Entity == LastTarget && QuakeCMotion::FEdict{LastTarget, LastTargetGeneration}.IsCurrent(Host);
}
bool FQuakeCPlayerTraceWalkWorld::Impact(FQuakeCPlayerWalkState& State, int32 Other, FString& Error)
{ if (!ImpactCallback) { Error=TEXT("Quake player collision requires impact dispatch"); return false; } return ImpactCallback(State,Other,Error); }
bool FQuakeCPlayerTraceWalkWorld::Relink(FQuakeCPlayerWalkState& State, FString& Error)
{ if (!RelinkCallback) { Error=TEXT("Quake player movement requires world relinking"); return false; } return RelinkCallback(State,Error); }
bool FQuakeCPlayerTraceWalkWorld::IsBsp(int32 Entity, bool& OutBsp, FString& Error)
{ if (!IsBspCallback) { Error=TEXT("Quake player movement requires ground entity solidity"); return false; } return IsBspCallback(Entity,OutBsp,Error); }

bool FQuakeCPlayerWalk::SlideMove(FQuakeCPlayerWalkState& State, float DeltaTime, IQuakeCPlayerWalkWorld& World,
    EQuakeCSlideBlock& OutBlocked, FQuakeCTraceResult* OutWallContact, FString& Error)
{
    using namespace QuakePlayerWalk;
    Error.Reset();
    OutBlocked = EQuakeCSlideBlock::None;
    if (!ValidState(State) || !FMath::IsFinite(DeltaTime) || DeltaTime < 0.f)
    { Error=TEXT("Invalid Quake player slide state"); return false; }
    QuakeCContactMotion::FSlide Slide(State.Velocity, DeltaTime);
    for (int32 SweepIndex = 0; SweepIndex < QuakeCContactMotion::MaxSlideSweeps; ++SweepIndex)
    {
        if (!State.bAlive || State.Velocity.IsZero()) break;
        FQuakeCTraceResult Hit;
        if (!Trace(World, State, Slide.Destination(State.Origin, State.Velocity), 0, Hit, Error)) return false;
        if (Hit.bAllSolid)
        {
            State.Velocity = FVector::ZeroVector;
            OutBlocked = Enclosed;
            break;
        }
        if (Hit.Fraction > 0.f)
        {
            State.Origin = Hit.EndPosition;
            Slide.BeginSegment(State.Velocity);
        }
        if (Hit.Fraction == 1.f) break;
        bool bAssignedGround = false;
        if (Hit.PlaneNormal.Z > QuakeCContactMotion::FloorNormalZ)
        {
            OutBlocked |= EQuakeCSlideBlock::Floor;
            bool bBsp = false;
            if (!World.IsBsp(Hit.HitEntity, bBsp, Error)) return false;
            if (bBsp)
            {
                State.Flags |= OnGround;
                State.GroundEntity = Hit.HitEntity;
                bAssignedGround = true;
            }
        }
        if (Hit.PlaneNormal.Z == 0.0)
        {
            OutBlocked |= EQuakeCSlideBlock::Wall;
            if (OutWallContact) *OutWallContact = Hit;
        }
        if (!World.Impact(State, Hit.HitEntity, Error)) return false;
        if (!ValidState(State)) { Error=TEXT("Quake player impact produced invalid state"); return false; }
        if (!State.bAlive) break;
        if (bAssignedGround && State.GroundEntity == Hit.HitEntity && !World.IsContactCurrent(Hit.HitEntity))
        {
            State.Flags &= ~OnGround;
            State.GroundEntity = 0;
        }
        if (!Slide.ResolveImpact(Hit.Fraction, Hit.PlaneNormal, State.Velocity))
        {
            OutBlocked = Cornered;
            break;
        }
    }
    return true;
}

bool FQuakeCPlayerWalk::WalkMove(FQuakeCPlayerWalkState& State, float DeltaTime, bool bNoStep,
    IQuakeCPlayerWalkWorld& World, FString& Error, FVector* OutWallNormal)
{
    using namespace QuakePlayerWalk;
    Error.Reset();
    if (OutWallNormal) *OutWallNormal = FVector::ZeroVector;
    if (!ValidState(State) || !FMath::IsFinite(DeltaTime) || DeltaTime < 0.f)
    { Error=TEXT("Invalid Quake player walk state"); return false; }
    const bool bWasOnGround=(State.Flags & OnGround) != 0;
    State.Flags &= ~OnGround;
    const FVector StartOrigin = State.Origin, StartVelocity = State.Velocity;
    FQuakeCTraceResult WallContact;
    EQuakeCSlideBlock Blocked = EQuakeCSlideBlock::None;
    if (!SlideMove(State, DeltaTime, World, Blocked, &WallContact, Error)) return false;
    if (!State.bAlive || !EnumHasAnyFlags(Blocked, EQuakeCSlideBlock::Wall) || (!bWasOnGround && State.WaterLevel == 0) ||
        State.MoveType != Walking || bNoStep || (State.Flags & WaterJump)) return true;

    const FVector NoStepOrigin = State.Origin, NoStepVelocity = State.Velocity;
    State.Origin = StartOrigin;
    FQuakeCTraceResult Hit;
    if (!Push(State, FVector::UpVector * StepHeight, World, Hit, Error)) return false;
    if (!State.bAlive) return true;

    const FVector StepVelocity(StartVelocity.X, StartVelocity.Y, 0.0);
    State.Velocity = StepVelocity;
    if (!SlideMove(State, DeltaTime, World, Blocked, &WallContact, Error)) return false;
    if (!State.bAlive) return true;
    const FVector Displacement = State.Origin - StartOrigin;
    if (Blocked != EQuakeCSlideBlock::None &&
        FMath::Max(FMath::Abs(Displacement.X), FMath::Abs(Displacement.Y)) < .03125)
    {
        if (!NudgePastCorner(State, StepVelocity, World, Blocked, WallContact, Error)) return false;
        if (!State.bAlive) return true;
    }
    if (EnumHasAnyFlags(Blocked, EQuakeCSlideBlock::Wall))
    {
        ApplyWallFriction(State, WallContact.PlaneNormal);
        if (OutWallNormal) *OutWallNormal = WallContact.PlaneNormal;
    }
    if (!Push(State, FVector::UpVector * (StartVelocity.Z * DeltaTime - StepHeight), World, Hit, Error)) return false;
    if (!State.bAlive) return true;
    if (Hit.PlaneNormal.Z <= QuakeCContactMotion::FloorNormalZ)
    {
        State.Origin = NoStepOrigin;
        State.Velocity = NoStepVelocity;
    }
    else if (State.Solid == SolidBsp)
    {
        // A stair landing writes ground state only for movers that use BSP solidity.
        State.Flags |= OnGround;
        State.GroundEntity = Hit.HitEntity;
    }
    return true;
}
