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
#include "QuakeBotWeapons.h"
#include "QuakeBotAim.h"

namespace
{
    double AmmunitionReserve(float Amount,float Cost,float Reserve)
    {
        return .75+.25*FMath::Clamp(double(Amount-Cost)/Reserve,0.0,1.0);
    }

    bool ValidInventory(const FQuakeBotWeapons::FInventory& Inventory)
    {
        return FMath::IsFinite(Inventory.Shells) && Inventory.Shells>=0 &&
            FMath::IsFinite(Inventory.Nails) && Inventory.Nails>=0 &&
            FMath::IsFinite(Inventory.Rockets) && Inventory.Rockets>=0 &&
            FMath::IsFinite(Inventory.Cells) && Inventory.Cells>=0 &&
            FMath::IsFinite(Inventory.WaterLevel) && Inventory.WaterLevel>=0 && Inventory.WaterLevel<=3;
    }
}

FQuakeBotWeapons::FChoice FQuakeBotWeapons::Choose(const FInventory& I,double Distance)
{
    if (!FMath::IsFinite(Distance) || Distance<0) return {};
    if ((I.Items&64u) && I.Cells>=1 && I.WaterLevel<2 && Distance<600) return {64,8};
    if ((I.Items&32u) && I.Rockets>=1 && Distance>=180 && Distance<1400) return {32,7};
    if ((I.Items&2u) && I.Shells>=2 && Distance<450) return {2,3};
    if ((I.Items&8u) && I.Nails>=2) return {8,5};
    if ((I.Items&4u) && I.Nails>=1) return {4,4};
    if ((I.Items&1u) && I.Shells>=1) return {1,2};
    return {4096,1};
}

double FQuakeBotWeapons::Utility(const FInventory& Inventory,uint32 Weapon,double Distance,double EnemyHeight,float Aggression,float RocketScale)
{
    const double Base=BaseUtility(Inventory,Weapon,Distance,EnemyHeight,Aggression);
    if (RocketScale==1.f || !FMath::IsFinite(RocketScale) || RocketScale<=0.f) return Base;
    return Weapon==32u ? Base*RocketScale : Weapon==64u ? Base/RocketScale : Base;
}

double FQuakeBotWeapons::BaseUtility(const FInventory& Inventory,uint32 Weapon,double Distance,double EnemyHeight,float Aggression)
{
    if (!ValidInventory(Inventory) || !FMath::IsFinite(Distance) || Distance<0 ||
        !FMath::IsFinite(EnemyHeight) || !FMath::IsFinite(Aggression)) return 0;
    if ((Inventory.Items&Weapon)==0) return 0;
    const double Range=FMath::Clamp(Distance,0.0,2048.0);
    const double Preference=FMath::Clamp(double(Aggression),0.0,1.0)-.5;
    switch (Weapon)
    {
    case 4096u:
        if (FMath::Abs(EnemyHeight)>48.0) return 0;
        return Distance<=80.0 ? 38.0+Preference*8.0 : FMath::Max(0.0,14.0-(Distance-80.0)*.1);
    case 1u:
        if (Inventory.Shells<1.f) return 0;
        return FMath::Max(8.0,70.0-Range*.055)*AmmunitionReserve(Inventory.Shells,1.f,10.f);
    case 2u:
        if (Inventory.Shells<2.f) return 0;
        return FMath::Max(6.0,100.0-Range*.085+Preference*10.0)*AmmunitionReserve(Inventory.Shells,2.f,14.f);
    case 4u:
        if (Inventory.Nails<1.f) return 0;
        return FMath::Max(22.0,68.0-FMath::Max(0.0,Range-600.0)*.025)*AmmunitionReserve(Inventory.Nails,1.f,15.f);
    case 8u:
        if (Inventory.Nails<2.f) return 0;
        return FMath::Max(26.0,86.0-FMath::Max(0.0,Range-650.0)*.032)*AmmunitionReserve(Inventory.Nails,2.f,24.f);
    case 16u:
    {
        // Its blast still reaches a thrower 160 units off, and a throw only goes as far as its
        // arc does: about 500 on the level, further down onto someone below, less up.
        FQuakeBotAim::FLob Lob;
        const double Across=FMath::Sqrt(FMath::Max(0.0,Distance*Distance-EnemyHeight*EnemyHeight));
        if (Inventory.Rockets<1.f || Distance<160.0 || !FQuakeBotAim::Lob(FVector::ZeroVector,FVector(Across,0,EnemyHeight),Inventory.Gravity,Lob))
            return 0;
        // Best dropped on someone below; a target above sees it coming and has it roll back.
        return (80.0-FMath::Abs(Range-320.0)*.05+Preference*8.0)*(EnemyHeight<-48.0 ? 1.15 : EnemyHeight>64.0 ? .7 : 1.0)*
            AmmunitionReserve(Inventory.Rockets,1.f,4.f);
    }
    case 32u:
        if (Inventory.Rockets<1.f || Distance<180.0 || Distance>=1600.0) return 0;
        return (94.0-FMath::Abs(Range-600.0)*.025+Preference*12.0)*
            (EnemyHeight>128.0 ? .72 : 1.0)*AmmunitionReserve(Inventory.Rockets,1.f,4.f);
    case 64u:
        if (Inventory.Cells<1.f || Inventory.WaterLevel>=2.f || Distance>=600.0) return 0;
        return (108.0-FMath::Max(0.0,Range-400.0)*.08)*AmmunitionReserve(Inventory.Cells,1.f,12.f);
    default:
        return 0;
    }
}

FQuakeBotWeapons::FChoice FQuakeBotWeapons::Choose(const FInventory& Inventory,double Distance,double EnemyHeight,
    uint32 CurrentWeapon,float Aggression,float RocketScale,bool bThrow)
{
    if (!Inventory.Arms.IsQuakes())
    {
        FChoice Choice;
        Choice.Gun=Inventory.Arms.Choose(Distance,EnemyHeight,Inventory.Gravity,Aggression,RocketScale,bThrow,CurrentWeapon!=0,Choice.Worth);
        Choice.Weapon=Inventory.Arms.Gun(Choice.Gun).Like; Choice.Impulse=Inventory.Arms.Gun(Choice.Gun).Impulse;
        return Choice;
    }
    static constexpr FChoice Choices[]={{4096u,1},{1u,2},{2u,3},{4u,4},{8u,5},{16u,6},{32u,7},{64u,8}};
    if (!bThrow)
    {   // a launcher with no throw to make
        FInventory Without=Inventory; Without.Items&=~16u;
        return Choose(Without,Distance,EnemyHeight,CurrentWeapon,Aggression,RocketScale);
    }
    FChoice Best;
    double BestUtility=0;
    for (const FChoice& Choice : Choices)
    {
        const double Score=Utility(Inventory,Choice.Weapon,Distance,EnemyHeight,Aggression,RocketScale)*Inventory.Arms.Scale(Choice.Impulse-1);
        if (Score>BestUtility)
        {
            BestUtility=Score;
            Best=Choice;
        }
    }
    double CurrentUtility=Utility(Inventory,CurrentWeapon,Distance,EnemyHeight,Aggression,RocketScale);
    for (const FChoice& Choice : Choices) if (Choice.Weapon==CurrentWeapon) CurrentUtility*=Inventory.Arms.Scale(Choice.Impulse-1);
    if (CurrentUtility>0 && BestUtility<=CurrentUtility*1.12+4.0)
    {
        for (const FChoice& Choice : Choices)
            if (Choice.Weapon==CurrentWeapon) return Choice;
    }
    return Best;
}
