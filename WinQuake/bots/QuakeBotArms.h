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
#include "../sv_bots.h"

/** What a bot makes of Quake II's or Quake III's weapons and things, where
 * those are the ones it has (sv_bots.h, BotSV_Arms). Quake's own stay with
 * FQuakeBotWeapons and FQuakeBotGoals, which ask here first. */
struct FQuakeBotArms
{
    // Fought with like one of Quake's, by its item bit, for how far to stand
    // off, whether to lead and what not to fire at the feet. A railgun is like
    // none of them.
    static constexpr uint32 Rail=1u<<30;
    struct FGun
    {
        uint8 Impulse;
        uint32 Like;
        float Speed;    // of what it fires; 0 hits at once
        float Worth;    // of finding one
        float Enough;   // shots
    };
    // How a grenade leaves the hand: along the view, and up. Quake III's goes at
    // Forward along the view raised by that much of its length.
    struct FThrow { double Forward=600.0,Up=200.0,Raised=0.0,Height=0.0; };
    struct FSituation
    {
        float Health=100.f,WaterLevel=0.f;
        bool bEnemy=false,bBurning=false,bLowAir=false,bQuad=false,bInvulnerable=false,bRecentlyHurt=false;
    };

    botarms_t Has{};
    // Evidence about the current visible opponent, supplied by the brain.
    float ContactSeconds=0.f,Weave=0.f;
    bool bSoundsWounded=false,bReloading=false,bFoeShielded=false,bFoeSuited=false;
    // They stand where a blast could throw them to their death, or any push along the shot
    bool bFoeAtDrop=false,bFoeBeforeDrop=false;

    // What to make of each in the time there is (FQuakeBotGunnery::Judge), or none
    bool bJudged=false;
    float Chance[16]={};
    double Scale(int32 Which) const { return bJudged && Which>=0 && Which<16 ? Chance[Which] : 1.0; }

    static FQuakeBotArms Of(int32 Entity) { FQuakeBotArms Arms; BotSV_Arms(Entity,&Arms.Has); return Arms; }
    bool IsQuakes() const { return Has.game==0; }
    const FGun& Gun(int32 Which) const;
    const FGun& InHand() const { return Gun(Has.weapon); }
    bool CanFire(int32 Which) const;
    // Better than what everyone always has
    bool IsArmed() const;
    double Utility(int32 Which,double Distance,double EnemyHeight,float Gravity,float Aggression,float RocketScale) const;
    // The one to have in hand, 0 for none. bHolding keeps the one there unless another is clearly better.
    int32 Choose(double Distance,double EnemyHeight,float Gravity,float Aggression,float RocketScale,bool bThrow,bool bHolding,double& OutUtility) const;
    int32 Launcher() const { return Has.game==2 ? 7 : 5; }
    // Whether to keep a shot for where someone in the air comes down. Only a rocket, whose
    // reload that's timed by: Quake III's BFG fires five a second and Quake II's has to
    // charge. Not at a battle suit, which its blast does nothing to.
    bool TimesLandings() const { return !IsQuakes() && Has.weapon==Launcher() && !bFoeSuited; }
    // Whether the blast of one on the floor beside someone is a way to push them
    bool PushesBeside(int32 Which) const { return !bFoeSuited && !IsQuakes() && (Which==Launcher() || (Has.game==3 && Which==9)); }
    bool TrackingBeam() const { return Has.game==3 && Has.weapon==6; }
    bool CoolingRail() const { return Has.game==3 && Has.weapon==7 && Has.refire>0; }
    float Spacing() const;
    bool ContinuePlasma(bool bAttacking,double Distance) const;
    FThrow Throw() const;
    // What it's worth to go and get, as FQuakeBotGoals::ItemWeight has it
    double ItemWeight(const botitem_t& Item,float Health,float Preference,bool bContested,float WaterLevel,float Wait=0.f) const;
    bool CanBreathe() const { return Has.suit>0.f || Has.breather>0.f; }
    // The impulse that uses something carried, or 0
    uint8 Use(const FSituation& Situation) const;
    // Opens what's opened by a shot, and hurts nobody near it
    static uint8 PlainImpulse(int32 Game,bool bShells) { return Game==2 ? 1 : bShells ? 2 : 1; }
};
