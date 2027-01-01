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

/** Where someone who's gone out of sight has got to, from how they were going
 * when last seen: nothing hidden is asked for. Of the guesses tried against
 * where bots really went, this missed by least. Going straight on missed by
 * half as much again, and so did making for the next good item; for someone
 * only heard, nothing did better than where the sound was. */
struct FQuakeBotForecast
{
    // Where the floor's own ways take someone who was at Here going at Motion,
    // once they've run Distance: round the corridor's bend, not through its
    // wall. At each place they go on much as they were more often than they
    // turn. The likeliest stretch of floor to be on by then.
    // Ways(From, To) gives each place that can be walked to from one.
    struct FStep { int32 To=INDEX_NONE; FVector At=FVector::ZeroVector; };
    static bool Along(int32 Start,const FVector& Here,const FVector& Motion,double Distance,
        TFunctionRef<void(int32 From,TArray<FStep>& To)> Ways,FVector& Out)
    {
        struct FWalker { int32 Node; FVector At,Way; double Left,Chance; };
        if (Start==INDEX_NONE || Motion.Size2D()<100.0 || Distance<=0.0) return false;
        TArray<FWalker> Now,Next,Done; TArray<FStep> To;
        Now.Add({Start,Here,Motion.GetSafeNormal2D(),Distance,1.0});
        for (int32 Round=0; Round<40 && !Now.IsEmpty(); ++Round)
        {
            Next.Reset();
            for (const FWalker& One : Now)
            {
                To.Reset(); Ways(One.Node,To);
                double Sum=0.0; TArray<double> Likely;
                for (const FStep& Step : To)
                {
                    const FVector Off=Step.At-One.At;
                    const double Size=Off.Size2D();
                    const double Weight=Size<8.0 ? 0.0 : FMath::Exp(3.0*FVector::DotProduct(One.Way,Off.GetSafeNormal2D()));
                    Likely.Add(Weight); Sum+=Weight;
                }
                if (Sum<=0.0) { Done.Add(One); continue; }
                for (int32 I=0; I<To.Num(); ++I)
                {
                    if (Likely[I]<=Sum*.03) continue;
                    const FVector Off=To[I].At-One.At; const double Size=Off.Size();
                    // Half the old heading, so a diagonal between two rows of places is no turn
                    FWalker On{To[I].To,To[I].At,(One.Way+Off.GetSafeNormal2D()).GetSafeNormal2D(),One.Left-Size,One.Chance*Likely[I]/Sum};
                    if (On.Way.IsNearlyZero()) On.Way=Off.GetSafeNormal2D();
                    if (On.Left<=0.0) { On.At=One.At+Off*(One.Left/Size); Done.Add(On); continue; }
                    FWalker* Same=Next.FindByPredicate([&](const FWalker& W) { return W.Node==On.Node && FVector::DotProduct(W.Way,On.Way)>.7; });
                    if (Same) { Same->Left=(Same->Left*Same->Chance+On.Left*On.Chance)/(Same->Chance+On.Chance); Same->Chance+=On.Chance; }
                    else Next.Add(On);
                }
            }
            Next.Sort([](const FWalker& A,const FWalker& B) { return A.Chance>B.Chance; });
            if (Next.Num()>24) Next.SetNum(24);
            Now=Next;
        }
        double Best=0.0;
        for (const FWalker& One : Done)
        {
            double Near=0.0; for (const FWalker& Other : Done) if (FVector::Dist(One.At,Other.At)<144.0) Near+=Other.Chance;
            if (Near>Best) { Best=Near; Out=One.At; }
        }
        return Best>0.0;
    }
};
