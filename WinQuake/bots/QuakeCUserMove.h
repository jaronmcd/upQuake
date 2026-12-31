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
#pragma once

#include "CoreMinimal.h"

/** Quake server command movement in Quake coordinates and units/second.
 * The caller supplies the current edict angles and water/ground state, plus
 * the result of Quake's leading-edge floor trace. This computes acceleration
 * only; collision, gravity, jumping and player state writeback are separate. */
struct FQuakeCUserMoveInput
{
    FVector Velocity = FVector::ZeroVector;
    FVector BodyAngles = FVector::ZeroVector;
    FVector ViewAngles = FVector::ZeroVector;
    float ForwardMove = 0.f;
    float SideMove = 0.f;
    float UpMove = 0.f;
    bool bOnGround = false;
    bool bEdgeDrop = false;
    bool bNoClip = false;
    bool bWalk = true;
    bool bTeleportLocked = false;
    int32 WaterLevel = 0;
};

struct FQuakeCUserMoveConfig
{
    float FrameTime = 0.f;
    float MaxSpeed = 320.f;
    float Friction = 4.f;
    float EdgeFriction = 2.f;
    float StopSpeed = 100.f;
    float Accelerate = 10.f;
};

class FQuakeCUserMove
{
public:
    // Whose player moves: 0 Quake's, 2 or 3 the other games', whose own
    // numbers stand in for the server's settings. Bots of one match can differ,
    // so it's each thread's own, and holds while one of these is in scope: a
    // bot's thinking, or a worker's whole task.
    class FPlaying
    {
    public:
        explicit FPlaying(int32 Game);
        ~FPlaying();
        FPlaying(const FPlaying&)=delete;
        FPlaying& operator=(const FPlaying&)=delete;
    private:
        int32 Before;
    };
    static int32 GetGame();
    static double RunSpeed();
    // Outputs are unchanged when an input or result is invalid.
    static bool Accelerate(const FQuakeCUserMoveInput& Input, const FQuakeCUserMoveConfig& Config,
        FVector& OutVelocity, FString& Error);
};
