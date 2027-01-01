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
#include "QuakeBotStyle.h"

class FQuakeCServer;
class FQuakeCHullTrace;
struct FQuakeCPlayerCommand;

/** Short, grounded combat movement. Does not replace special-link navigation. */
class FQuakeBotCombatMovement
{
public:
    struct FRange { float Near=0,Far=0; };
    // Stack-local to one decision; no QuakeC may run between its probes.
    struct FProbeBatch { TArray<FBox> Triggers; bool bCaptured=false; };
    static FRange GetRange(uint32 Weapon,bool bAggressive=false,float Scale=1.f);
    // bWade lets the floor be under water a player wades in (no floor in
    // deeper water is within its reach); never slime or lava.
    static bool CanWalk(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch=nullptr,bool bWade=false);
    // CanWalk on the flat only: its sweep is blocked by a stair up, and its
    // floor lost two stairs down. This follows the floor as Quake's walk
    // does, up or down a step (18) each 16 units, over no liquid and clear
    // of the triggers CanWalk avoids; momentum isn't forecast. For a bot
    // that would otherwise stand still, where no way is clear on the flat.
    static bool CanWalkStairs(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch=nullptr,bool bWade=false);
    // A way off a ledge: floor along Direction within Distance ends, and a
    // run that way, played as Quake moves a player, comes down onto dry
    // floor no more than 240 units below (QuakeC hurts a landing from 650
    // units a second, about 260), clear of the triggers CanWalk avoids.
    // OutLanding is where it comes down.
    static bool CanDrop(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch=nullptr,FVector* OutLanding=nullptr);
    // A way through water for a swimmer, which no floor holds up: the body
    // swept along Direction for Distance meets nothing and stays in water
    // or air, never slime, lava or the sky, clear of the triggers CanWalk
    // avoids.
    static bool CanSwim(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& Direction,float Distance,bool& bSafe,FString& Error,FProbeBatch* Batch=nullptr);
    // How far a bot could be thrown from Origin along Direction before it
    // goes over into lava or slime, up to Most: Most when a wall, a safe
    // drop or nothing burning is in the way.
    static bool BurningRoom(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,
        const FVector& Origin,const FVector& Direction,double Most,double& OutRoom,FString& Error,
        TConstArrayView<FBox> Voids={},double Step=8.0);
    // The voids under another game's map: its hurt triggers that kill at once. BurningRoom
    // counts a drop into one as into lava.
    static bool CaptureVoids(FQuakeCServer& Server,TArray<FBox>& Out,FString& Error);
    // What this bot keeps back from in a fight, as it does from lava
    void SetVoids(TConstArrayView<FBox> InVoids) { Voids=TArray<FBox>(InVoids); }
    // The floor a bot fighting keeps behind it, away from its opponent, before lava or slime.
    static constexpr double KnockRoom=128.0;
    // Whether a jump's flight, from the floor it leaves, is clear of triggers
    // and nowhere a knock could end in lava or slime.
    static bool ClearOfHazards(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,TConstArrayView<FVector> Path,bool& bClear,FString& Error);
    // Keep horizontal movement in world space while combat owns the view.
    static void ApplyWorldMove(const FVector& Move,FQuakeCPlayerCommand& Command);
    // The same for a swimmer, up and down with it. Swimming takes the whole
    // view pitch, so the forward move climbs or dives as the view does:
    // SwimWish is where a command swims to, ApplySwimMove sends a swimmer
    // there beneath its own view.
    static FVector SwimWish(const FQuakeCPlayerCommand& Command);
    static void ApplySwimMove(const FVector& Move,FQuakeCPlayerCommand& Command);
    bool Update(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,
        const FVector& Enemy,uint32 Weapon,bool bAggressive,float Time,float Skill,FVector& OutMove,FString& Error,float RangeScale=1.f);
    // Whether to jump this frame, fighting on the ground, as people do: in
    // spells of a hop every few seconds, along the way the bot is already
    // going (Move, this frame's world move), and only where the whole flight
    // is clear and comes down on dry floor near its own height, no nearer
    // Enemy than Near (the range the bot keeps) unless farther than it was.
    bool Hop(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Entity,const FVector& Origin,const FVector& Enemy,float Near,
        const FVector& Move,float Time,float Skill,bool& bOutJump,FString& Error);
    // A hop's jump is held as long as a person holds the key, into the air.
    bool IsHopHeld(float Time) const { return Time<HopHeldUntil; }
    void SteerHop(const FVector& Origin,const FVector& Velocity,float Time,FQuakeCPlayerCommand& Command) const;
    int32 GetHops() const { return Hops; }
    void SetHabits(const FQuakeBotHabits& InHabits) { Habits=InHabits; }
    void Reset();
    const TCHAR* GetActivity() const;
    int32 GetBlockedMoves() const { return BlockedMoves; }
private:
    TArray<FBox> Voids;
    // How long the next side is held, and how it leans, as people strafe.
    FQuakeBotHabits Habits;
    float DrawHold(float Skill);
    float DrawLean(bool bReversing);
    uint32 LastWeapon=0;
    int32 RangeDirection=0,StrafeSign=1,StrafeEntity=INDEX_NONE,BlockedMoves=0;
    float LastTime=-1.f,NextStrafeTime=0.f;
    float SideBlockedSince=-1.f,SideCommittedUntil=-1.f;
    // The side's lean, toward the enemy (+) or away, as the sine of its angle off sideways.
    float Lean=0.f;
    // A way found when none wanted was clear, up or down stairs or not, and until when it is kept.
    FVector Kept=FVector::ZeroVector;
    float KeptUntil=-1.f;
    bool bKeptStairs=false;
    bool bHasStrafePlan=false;
    FRandomStream Random;
    // Hops: whether this spell of the fight is one of hopping and until
    // when, the next hop, how long the key is held. Their own stream, so the
    // strafe draws are the same as without them.
    float HopSpellUntil=-1.f,NextHopTime=-1.f,HopHeldUntil=-1.f,LastHopThink=-1.f;
    FVector HopLanding=FVector::ZeroVector;
    float HopLandingTime=-1.f;
    bool bHopSpell=false;
    int32 HopEntity=INDEX_NONE,Hops=0;
    FRandomStream HopRandom;
};
