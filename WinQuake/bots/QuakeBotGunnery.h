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

/** What a bot's guns are worth in the time it has to use them: how much each
 * could do before its target is out of sight, counting the time to bring it
 * up, what's left to fire, and how well this bot has been hitting with it
 * from there. The damage and rates are id's for each game. Guns are numbered
 * as botarms_t has them, and Quake's own 0 to 7, as Bot_Hit does. */
class FQuakeBotGunnery
{
public:
    struct FGun
    {
        float Damage=0.f;   // of everything one shot sends out, in deathmatch
        float Refire=1.f;
        float Speed=0.f;    // of what it fires; 0 hits at once
        float Near=0.f,Fall=1.f;    // the part of it a skilled bot lands at 150 units, and how far off that's down to a third
        int32 Uses=1;       // what one shot takes of what's counted
    };
    static constexpr int32 Most=16;
    static const FGun* Gun(int32 Game,int32 Which);
    // To put one away and have another up
    static double Draw(int32 Game) { return Game==2 ? .8 : Game==3 ? .45 : 0.0; }
    // What's expected to land before anything's been learned
    static double Share(const FGun& Gun,double Distance);

    // It used Rounds of what one takes at someone it saw Distance off and Height above it.
    void Fired(int32 Game,int32 Which,int32 Rounds,double Distance,double Height,float Time);
    // Each frame: it has Which out with Rounds to fire, and had the trigger down
    // as of LastThink or not. What's gone since was fired at whoever it had
    // then, who may be dead by now, or not who it has next.
    void Count(int32 Game,int32 Which,int32 Rounds,bool bTrigger,float LastThink,float Time);
    // and then who it has now, that far off.
    void Target(const FVector& Off,float Time) { Aimed=Off; AimedTime=Time; }
    // One of them hurt someone, for that much before armor.
    void Hit(int32 Game,int32 Which,float Damage,float Time);
    // How it does with one from there, 1 being as expected
    double Form(int32 Which,double Distance,double Height) const;
    // The damage to hope for within Window seconds, if it's Ready to fire
    // after that many, with Shots left (negative: needs none).
    double Expected(int32 Game,int32 Which,double Distance,double Height,double Window,double Ready,int32 Shots) const;
    // What to multiply each gun's worth by, where bit Which of Have is set.
    // InHand is ready after Refire, the others once they're drawn as well.
    void Judge(int32 Game,uint32 Have,const int32* Shots,int32 InHand,double Refire,double Distance,double Height,double Window,float* Out) const;
    void Reset() { *this=FQuakeBotGunnery(); }

    // How long someone stays in sight, going on as they are: Clear is whether
    // the bot would see them there. Sweep is how far along a line they can go.
    // Whoever goes behind something is often back, so it never counts on less
    // than Shortest. Much less than Longest to plan in, and no gun would seem
    // worth the time to draw it.
    static constexpr double Longest=2.2,Shortest=.7;
    static double Window(const FVector& Origin,const FVector& Velocity,float Weave,
        TFunctionRef<double(const FVector& From,const FVector& To)> Sweep,TFunctionRef<bool(const FVector& At)> Clear);

    int32 GetShots() const { return Shots; }
    int32 GetHits() const { return Hits; }
private:
    static constexpr int32 Ranges=4,Heights=3;
    static int32 Place(double Distance,double Height);
    struct FRecord { float Expected=0.f,Dealt=0.f; };
    struct FShot { int32 Which=0,Place=0; float Time=0.f,Flight=0.f,Left=0.f; bool bHit=false; };
    int32 Plays=-1,Shots=0,Hits=0;
    FRecord Guns[Most],Places[Most][Ranges*Heights];
    TArray<FShot> Away;
    int32 CountedGun=INDEX_NONE,CountedRounds=-1;
    FVector Aimed=FVector::ZeroVector,TriggerOff=FVector::ZeroVector;
    float AimedTime=-1000.f,LastTrigger=-1000.f;
    bool bTriggerAimed=false;
};
