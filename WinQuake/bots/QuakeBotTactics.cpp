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
#include "QuakeBotTactics.h"

void FQuakeBotTactics::Reset()
{
    Decision=FDecision();
    LastTime=RetreatUntil=-1.f;
}

FQuakeBotTactics::FDecision FQuakeBotTactics::Update(const FContext& Context,float Time)
{
    if (!FMath::IsFinite(Time) || !FMath::IsFinite(Context.Health) || !FMath::IsFinite(Context.Armor) ||
        !FMath::IsFinite(Context.ArmorType) || !FMath::IsFinite(Context.Distance) || Context.Distance<0 ||
        !FMath::IsFinite(Context.EnemyHeight) || !FMath::IsFinite(Context.RecentDamage) || !FMath::IsFinite(Context.Aggression))
    {
        Reset();
        Decision.Reason=TEXT("invalid combat context");
        return Decision;
    }
    if (LastTime>=0.f && Time<LastTime) Reset();
    LastTime=Time;
    const bool bWasRetreating=Decision.bRetreat;
    const bool bWasChasing=Decision.bChase;
    const float Aggression=FMath::Clamp(Context.Aggression,0.f,1.f);
    const double Health=FMath::Max(0.0,double(Context.Health));
    const double Absorption=FMath::Clamp(double(Context.ArmorType),0.0,.8);
    const double EffectiveArmor=FMath::Min(FMath::Max(0.0,double(Context.Armor)),Health*Absorption/(1.0-Absorption));
    const auto Weapon=FQuakeBotWeapons::Choose(Context.Inventory,Context.Distance,Context.EnemyHeight,0,Aggression);
    const double WeaponUtility=!Context.Inventory.Arms.IsQuakes() ? Weapon.Worth : FQuakeBotWeapons::Utility(Context.Inventory,Weapon.Weapon,Context.Distance,Context.EnemyHeight,Aggression);
    double Confidence=40.0+(Health+EffectiveArmor-100.0)*.25+(WeaponUtility-50.0)*.45+(Aggression-.5)*24.0;
    Confidence-=FMath::Clamp((Context.EnemyHeight-96.0)*.1,0.0,24.0);
    Confidence-=FMath::Clamp(double(Context.RecentDamage)*.35,0.0,20.0);
    if (Health<80.0 && EffectiveArmor<40.0) Confidence-=12.0;
    if ((Context.Inventory.Items&(1u<<22))!=0) Confidence+=24.0;
    if ((Context.Inventory.Items&(1u<<20))!=0) Confidence+=30.0;
    const auto& Has=Context.Inventory.Arms.Has;
    if (Has.game==2 && Has.power && Has.cells>0)
    {
        // The shield can save two damage per cell. A screen only guards
        // the front, so give it less credit in a fight.
        const bool bShield=(Has.held&(1u<<7))!=0;
        Confidence+=FMath::Min(bShield ? 18. : 8.,Has.cells*(bShield ? .4 : .15));
    }
    if (Has.game==3)
    {
        // Count only effects with time left to use them. A suit stops
        // splash but a direct hit can still kill a wounded player.
        if (Has.suit>1.f) Confidence+=18.;
        if (Has.haste>1.f && Context.Distance>320.) Confidence+=8.;
        if (Has.regen>2.f && Health<100. && Context.RecentDamage<15.f) Confidence+=6.;
    }
    // Nobody stands up to a quad without one, or can hurt who can't be hurt.
    const bool bOutmatched=(Context.FoePowers&BOTPOWER_GLOW)!=0 && (Context.Inventory.Items&((1u<<22)|(1u<<20)))==0;
    if (bOutmatched) Confidence-=38.0;
    if (Context.FoePowers&BOTPOWER_SUIT) Confidence-=10.0;
    // A screen only guards the front.
    Confidence-=Context.FoeArmor==2 ? 12.0 : Context.FoeArmor==1 ? 5.0 : 0.0;
    Decision.Confidence=static_cast<float>(FMath::Clamp(Confidence,0.0,100.0));
    Decision.bRetreat=Decision.bChase=false;
    if (!Context.bVisibleEnemy && !Context.bRecentThreat)
    {
        RetreatUntil=-1.f;
        Decision.Reason=TEXT("no recent threat");
        return Decision;
    }

    const bool bUnableToFight=WeaponUtility<=14.0;
    const bool bCritical=Health<=25.0 || Health+EffectiveArmor<=45.0;
    const bool bUnderPressure=Context.RecentDamage>=35.f && Decision.Confidence<48.f;
    const bool bShouldRetreat=bUnableToFight || bCritical || bUnderPressure || Decision.Confidence<34.f;
    if (bShouldRetreat) RetreatUntil=Time+.8f;
    const bool bReadyToFight=Decision.Confidence>=52.f ||
        (!bOutmatched && Health>=90.0 && WeaponUtility>=45.0 && Context.RecentDamage<10.f && Context.EnemyHeight<=128.0);
    Decision.bRetreat=bShouldRetreat || (bWasRetreating && (Time<RetreatUntil || !bReadyToFight));
    if (Decision.bRetreat)
    {
        Decision.Reason=bUnableToFight ? TEXT("rearming before fighting") : bCritical ? TEXT("escaping critical health") :
            bOutmatched ? TEXT("avoiding a powerup") : Context.RecentDamage>=20.f ? TEXT("breaking sustained incoming fire") : TEXT("retreating from a poor fight");
        return Decision;
    }

    const float ChaseThreshold=FMath::Lerp(66.f,50.f,Aggression)-(bWasChasing ? 6.f : 0.f)-
        ((Context.FoePowers&BOTPOWER_REGEN) ? 8.f : 0.f);   // left alone, they heal
    Decision.bChase=!bOutmatched && Decision.Confidence>=ChaseThreshold && Context.EnemyHeight<=200.0;
    Decision.Reason=Decision.bChase ? (Context.bVisibleEnemy ? TEXT("pressing combat advantage") : TEXT("pursuing last sighting")) :
        Context.EnemyHeight>200.0 ? TEXT("holding below an elevated enemy") : TEXT("holding weapon range");
    return Decision;
}
