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
#include "QuakeBotGoals.h"

/** The round of a map's big items, as Quake III's players run it. What an
 * item is worth going to first depends on what's back, or nearly, by the time
 * it's been taken: two armors run one after the other beat a nearer one that
 * leads nowhere. */
struct FQuakeBotRounds
{
    struct FStop
    {
        double Weight=0;	// as FQuakeBotGoals has it
        double Due=0;		// seconds until it's there, 0 if it is
    };
    // Someone else may get there first, more likely the later it is.
    static constexpr double Chance=.75;
    static constexpr int32 Longest=3;
    static constexpr double Speed=320.0;

    // The most a round beginning with First brings for the time it takes, in
    // FQuakeBotGoals::Score's terms: First's own score if nothing is worth
    // going on to. Travel is the seconds to First, Surcharge what else its
    // score has against it, and Leg those from one
    // stop to another, negative where there's no way. OutNext is where it
    // goes on to, or INDEX_NONE.
    static double Best(int32 First,double Travel,double Surcharge,TConstArrayView<FStop> Stops,TFunctionRef<double(int32,int32)> Leg,int32& OutNext)
    {
        OutNext=INDEX_NONE;
        if (!Stops.IsValidIndex(First) || !FMath::IsFinite(Travel) || Travel<0) return 0;
        const double Arrive=FMath::Max(Travel,Stops[First].Due);
        const double Alone=FQuakeBotGoals::Score(Stops[First].Weight,Arrive*Speed+Surcharge);
        double Most=Alone;
        for (int32 Next=0; Next<Stops.Num(); ++Next)
        {
            if (Next==First) continue;
            const double After=Follow(Stops,Leg,1u<<First,First,Next,Arrive,Surcharge,Stops[First].Weight,Chance,2);
            if (After>Most) { Most=After; OutNext=Next; }
        }
        return Most;
    }

private:
    static double Follow(TConstArrayView<FStop> Stops,TFunctionRef<double(int32,int32)> Leg,uint32 Been,int32 From,int32 To,
        double Time,double Surcharge,double Worth,double Likely,int32 Length)
    {
        if (To>=32 || (Been&(1u<<To))) return 0;
        const double Way=Leg(From,To);
        if (!FMath::IsFinite(Way) || Way<0) return 0;
        Time=FMath::Max(Time+Way,Stops[To].Due);
        Worth+=Stops[To].Weight*Likely;
        double Most=FQuakeBotGoals::Score(Worth,Time*Speed+Surcharge);
        if (Length<Longest)
            for (int32 Next=0; Next<Stops.Num(); ++Next)
                Most=FMath::Max(Most,Follow(Stops,Leg,Been|(1u<<To),To,Next,Time,Surcharge,Worth,Likely*Chance,Length+1));
        return Most;
    }
};
