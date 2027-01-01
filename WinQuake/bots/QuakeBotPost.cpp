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
#include "QuakeBotPost.h"

bool FQuakeBotPost::Plan(const TArray<FQuakeBotNavigation::FNode>& Nodes,const TArray<FQuakeBotNavigation::FLink>& Links,const TArray<uint8>& Clear,
    const FVector& Item,const FVector& Hint,double Within,TFunctionRef<bool(const FVector&,const FVector&,bool&)> Sight,
    TFunctionRef<bool(const FVector&,const FVector&,bool&)> Walk,FResult& Out)
{
    Out=FResult();
    if (Item.ContainsNaN() || Hint.ContainsNaN() || Clear.Num()!=Nodes.Num()) return true;
    const FVector Stand(0,0,24),Eye(0,0,22);
    // What's round the item, and which of it is seen from there
    struct FNear { int32 Node; double Distance; bool bSeen=false; };
    TArray<FNear> Near;
    for (int32 I=0; I<Nodes.Num(); ++I)
    {
        const FVector At=Nodes[I].Origin+Stand;
        const double Distance=FVector::Dist2D(At,Item);
        if (Clear[I] && Distance<=768.0 && FMath::Abs(At.Z-Item.Z)<=160.0) Near.Add({I,Distance});
    }
    Near.Sort([](const FNear& A,const FNear& B) { return A.Distance<B.Distance; });
    if (Near.Num()>72) Near.SetNum(72);
    for (FNear& One : Near)
        if (!Sight(Item+Eye,Nodes[One.Node].Origin+Stand+Eye,One.bSeen)) return false;
    const auto Find=[&](int32 Node) { return Near.FindByPredicate([&](const FNear& One) { return One.Node==Node; }); };
    // Someone comes into the room where a way leads from out of sight to in it.
    struct FEntrance { FVector At; double Weight; };
    TArray<FEntrance> Entrances;
    for (const FNear& From : Near)
    {
        if (From.bSeen) continue;
        for (int32 J=0; J<Nodes[From.Node].LinkCount; ++J)
        {
            const int32 Link=Nodes[From.Node].FirstLink+J;
            if (!Links.IsValidIndex(Link)) continue;
            const FNear* To=Find(Links[Link].Target);
            if (!To || !To->bSeen || To->Distance<128.0) continue;
            const FVector At=Nodes[To->Node].Origin+Stand+Eye;
            if (Entrances.ContainsByPredicate([&](const FEntrance& One) { return FVector::DistSquared(One.At,At)<160.0*160.0; })) continue;
            double Weight=1.0;
            if (!Hint.IsNearlyZero())
                Weight+=3.0*FMath::Max(0.0,FVector::DotProduct((At-Item).GetSafeNormal2D(),Hint.GetSafeNormal2D()));
            Entrances.Add({At,Weight});
        }
    }
    if (Entrances.IsEmpty()) return true;
    Entrances.Sort([](const FEntrance& A,const FEntrance& B) { return A.Weight>B.Weight; });
    if (Entrances.Num()>6) Entrances.SetNum(6);
    struct FSpot { FVector At,Watch; int32 Seen; double Score; };
    TArray<FSpot> Spots;
    for (const FNear& One : Near)
    {
        const FVector At=Nodes[One.Node].Origin+Stand;
        if (!One.bSeen || One.Distance<96.0 || One.Distance>FMath::Min(Reach,Within) || FMath::Abs(At.Z-Item.Z)>48.0) continue;
        // It watches the likeliest it can see, and others count if they're
        // seen without looking away from that one. Not from in the way.
        const FEntrance* Watched=nullptr; double Worth=0; int32 Seen=0; bool bInTheWay=false;
        for (const FEntrance& Way : Entrances)
        {
            const double Distance=FVector::Dist(At+Eye,Way.At);
            if (Distance<160.0) { bInTheWay=true; break; }
            bool bSees=false;
            if (Distance>900.0) continue;
            if (!Sight(At+Eye,Way.At,bSees)) return false;
            if (!bSees) continue;
            if (Watched && FVector::DotProduct((Way.At-At).GetSafeNormal2D(),(Watched->At-At).GetSafeNormal2D())<.64) continue;
            if (!Watched) Watched=&Way;
            Worth+=Way.Weight; ++Seen;
        }
        if (bInTheWay || !Watched) continue;
        Spots.Add({At,Watched->At,Seen,Worth-One.Distance/512.0});
    }
    Spots.Sort([](const FSpot& A,const FSpot& B) { return A.Score>B.Score; });
    for (int32 I=0; I<FMath::Min(5,Spots.Num()); ++I)
    {
        bool bWalks=false;
        if (!Walk(Item,Spots[I].At,bWalks)) return false;
        if (!bWalks) continue;
        Out.bFound=true; Out.Stand=Spots[I].At; Out.Watch=Spots[I].Watch; Out.Entrances=Spots[I].Seen;
        break;
    }
    return true;
}
