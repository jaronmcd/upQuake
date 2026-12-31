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
#include "QuakeBotWeapons.h"

/** Resource and engagement decisions supplied with the brain's observations. */
class FQuakeBotTactics
{
public:
    struct FContext
    {
        float Health=100,Armor=0,ArmorType=0;
        FQuakeBotWeapons::FInventory Inventory;
        double Distance=0,EnemyHeight=0;
        bool bVisibleEnemy=false,bRecentThreat=false;
        float RecentDamage=0,Aggression=.5f;
        // What's been seen on the opponent (FQuakeBotOpponent): its power armor, and BOTPOWER_*
        int32 FoeArmor=0,FoePowers=0;
    };
    struct FDecision
    {
        float Confidence=0;
        bool bRetreat=false,bChase=false;
        const TCHAR* Reason=TEXT("no recent threat");
    };
    FDecision Update(const FContext& Context,float Time);
    void Reset();
    const FDecision& GetDecision() const { return Decision; }
private:
    FDecision Decision;
    float LastTime=-1.f,RetreatUntil=-1.f;
};
