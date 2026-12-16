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
#include "QuakeCUserMove.h"
#include "QuakeCOrientation.h"

namespace
{
    constexpr double AirControlSpeed = 30.0;
    constexpr double SwimSpeedScale = .7;
    constexpr double IdleSinkSpeed = 60.0;

    FVector RotateCommand(const FVector& Angles, double Forward, double Side)
    {
        return QuakeCOrientation::Basis(Angles).TransformVector(FVector(Forward, -Side, 0.0));
    }

    bool FiniteVector(const FVector& Value)
    {
        return !Value.ContainsNaN() && Value.GetAbsMax() <= MAX_flt;
    }

    FVector AccelerateAlong(const FVector& Velocity, const FVector& Direction, double SpeedToAdd,
        double TargetSpeed, const FQuakeCUserMoveConfig& Config)
    {
        const double Budget = Config.Accelerate * TargetSpeed * Config.FrameTime;
        return Velocity + Direction * FMath::Clamp(SpeedToAdd, 0.0, Budget);
    }

    FVector Swim(const FQuakeCUserMoveInput& Input, const FQuakeCUserMoveConfig& Config)
    {
        FVector Desired = RotateCommand(Input.ViewAngles, Input.ForwardMove, Input.SideMove);
        const bool bIdle = Input.ForwardMove == 0.f && Input.SideMove == 0.f && Input.UpMove == 0.f;
        Desired.Z += bIdle ? -IdleSinkSpeed : Input.UpMove;
        const double RequestedSpeed = Desired.Size();
        const double TargetSpeed = FMath::Min<double>(RequestedSpeed, Config.MaxSpeed) * SwimSpeedScale;

        const double Speed = Input.Velocity.Size();
        const double SpeedAfterDrag = FMath::Max(0.0, Speed - Config.FrameTime * Speed * Config.Friction);
        const FVector Velocity = Speed > 0.0 ? Input.Velocity * (SpeedAfterDrag / Speed) : Input.Velocity;
        return RequestedSpeed > 0.0
            ? AccelerateAlong(Velocity, Desired / RequestedSpeed, TargetSpeed - SpeedAfterDrag, TargetSpeed, Config)
            : Velocity;
    }

    FVector MoveOnLand(const FQuakeCUserMoveInput& Input, const FQuakeCUserMoveConfig& Config)
    {
        const float Forward = Input.bTeleportLocked ? FMath::Max(Input.ForwardMove, 0.f) : Input.ForwardMove;
        FVector Desired = RotateCommand(Input.BodyAngles, Forward, Input.SideMove);
        Desired.Z = Input.bWalk ? 0.0 : Input.UpMove;
        const double RequestedSpeed = Desired.Size();
        const double TargetSpeed = FMath::Min<double>(RequestedSpeed, Config.MaxSpeed);
        const FVector Direction = RequestedSpeed > 0.0 ? Desired / RequestedSpeed : FVector::ZeroVector;
        if (Input.bNoClip)
        {
            return Direction * TargetSpeed;
        }

        FVector Velocity = Input.Velocity;
        const double PlanarSpeed = Input.bOnGround ? Velocity.Size2D() : 0.0;
        if (PlanarSpeed > 0.0)
        {
            const double Friction = Config.Friction * (Input.bEdgeDrop ? Config.EdgeFriction : 1.f);
            const double Loss = Config.FrameTime * FMath::Max<double>(PlanarSpeed, Config.StopSpeed) * Friction;
            Velocity *= FMath::Max(0.0, PlanarSpeed - Loss) / PlanarSpeed;
        }
        const double ControlSpeed = Input.bOnGround ? TargetSpeed : FMath::Min(TargetSpeed, AirControlSpeed);
        return AccelerateAlong(Velocity, Direction, ControlSpeed - FVector::DotProduct(Velocity, Direction), TargetSpeed, Config);
    }
}

bool FQuakeCUserMove::Accelerate(const FQuakeCUserMoveInput& Input, const FQuakeCUserMoveConfig& Config,
    FVector& OutVelocity, FString& Error)
{
    Error.Reset();
    if (!FiniteVector(Input.Velocity) || !FiniteVector(Input.BodyAngles) || !FiniteVector(Input.ViewAngles) ||
        !FMath::IsFinite(Input.ForwardMove) || !FMath::IsFinite(Input.SideMove) || !FMath::IsFinite(Input.UpMove) ||
        !FMath::IsFinite(Config.FrameTime) || Config.FrameTime < 0.f || !FMath::IsFinite(Config.MaxSpeed) || Config.MaxSpeed < 0.f ||
        !FMath::IsFinite(Config.Friction) || Config.Friction < 0.f || !FMath::IsFinite(Config.EdgeFriction) || Config.EdgeFriction < 0.f ||
        !FMath::IsFinite(Config.StopSpeed) || Config.StopSpeed < 0.f || !FMath::IsFinite(Config.Accelerate) || Config.Accelerate < 0.f ||
        Input.WaterLevel < 0 || Input.WaterLevel > 3)
    { Error = TEXT("Invalid Quake player movement input"); return false; }

    const FVector Velocity = Input.WaterLevel >= 2 && !Input.bNoClip ? Swim(Input, Config) : MoveOnLand(Input, Config);
    if (!FiniteVector(Velocity)) { Error = TEXT("Quake player movement produced invalid velocity"); return false; }
    OutVelocity = Velocity;
    return true;
}
