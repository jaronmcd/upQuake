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
#include "QuakeBotArms.h"

/** Original-Quake weapon preference. Impulses still go through the
 * selected QuakeC program, which owns weapon changes and ammo consumption. */
struct FQuakeBotWeapons
{
    // Gravity is the world's, which decides how far a grenade's arc reaches.
    struct FInventory { uint32 Items=0; float Shells=0, Nails=0, Rockets=0, Cells=0, WaterLevel=0, Gravity=800;
        FQuakeBotArms Arms; };
    // Of the other games' (Arms), Weapon is the one of Quake's it's like, and Gun which it is.
    // One that's nothing has no impulse.
    struct FChoice { uint32 Weapon=4096; uint8 Impulse=1; int32 Gun=0; double Worth=0; };
    static FChoice Choose(const FInventory& Inventory,double Distance);
    // Contextual choices retain a usable held weapon until a meaningful
    // improvement is available. Utility also supplies combat confidence.
    // RocketScale is a style's taste: it scales the launcher and, inversely, the lightning gun.
    static FChoice Choose(const FInventory& Inventory,double Distance,double EnemyHeight,uint32 CurrentWeapon,float Aggression,float RocketScale=1.f,bool bThrow=true);
    static double Utility(const FInventory& Inventory,uint32 Weapon,double Distance,double EnemyHeight,float Aggression=.5f,float RocketScale=1.f);
private:
    static double BaseUtility(const FInventory& Inventory,uint32 Weapon,double Distance,double EnemyHeight,float Aggression);
};
