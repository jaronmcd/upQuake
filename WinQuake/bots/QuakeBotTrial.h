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
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

/**
 * Half-roster trials for combat rules. A rule that changes every bot at once
 * can't be judged by a match's frags: one that helps everyone hit lifts both
 * sides', one that helps everyone dodge lowers them. Under -QuakeBotTrial=a or
 * =b only half the roster gets a rule that asks Applies, and the score card's
 * trial comparison sets that half against the other in the same matches.
 *
 * The halves go by pairs of slots, 0 and 3 against 1 and 2, then 4 and 7
 * against 5 and 6, because the characters' personalities alternate slot by
 * slot: each half of a four-bot match has one of each. Running a and b swaps
 * the halves, which cancels whatever a slot's spawn order gives it.
 * Without the switch, as in play, every bot gets every rule.
 */
struct FQuakeBotTrial
{
    static bool Applies(int32 Entity)
    {
        static const int32 Half = HalfFrom(TEXT("QuakeBotTrial="));
        return Half == 0 || InHalf(Entity, Half);
    }
    // The style evaluation's halves, -QuakeBotStyleHalf=a|b, on the same
    // pairing but a switch of their own: sharing -QuakeBotTrial would also
    // give one half every rule under trial, and credit it to the style.
    static bool PlaysEvolvedStyle(int32 Entity)
    {
        static const int32 Half = HalfFrom(TEXT("QuakeBotStyleHalf="));
        return Half != 0 && InHalf(Entity, Half);
    }
    // And judging guns, dodging several missiles and forecasts, -QuakeBotFightTrial=a|b.
    static bool FightsByEstimate(int32 Entity)
    {
        static const int32 Half = HalfFrom(TEXT("QuakeBotFightTrial="));
        return Half == 0 || InHalf(Entity, Half);
    }
    static bool InHalf(int32 Entity, int32 Half)
    {
        const int32 Slot = Entity - 2;
        const bool bFirst = ((Slot & 1) ^ ((Slot >> 1) & 1)) == 0;
        return Half == 1 ? bFirst : !bFirst;
    }
private:
    static int32 HalfFrom(const TCHAR* Switch)
    {
        FString Value;
        if (!FParse::Value(FCommandLine::Get(), Switch, Value)) return 0;
        return Value.Equals(TEXT("a"), ESearchCase::IgnoreCase) ? 1 : Value.Equals(TEXT("b"), ESearchCase::IgnoreCase) ? 2 : 0;
    }
};
