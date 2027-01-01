// Copyright (C) 2026 the upQuake developers
// Licensed under GPL version 2 or later. See LICENSE.
// How Quake II's and III's bots control a map's items: the round they run,
// and where they hold a room from.
#include "QuakeBotPost.h"
#include "QuakeBotRounds.h"
#include <cassert>
#include <cstdio>

static void Rounds()
{
    using FStop=FQuakeBotRounds::FStop;
    // Places along a line, by the seconds it takes to get to them from 0
    double At[4]={2.,-2.5,4.,40.};
    const auto Leg=[&](int32 A,int32 B) { return FMath::Abs(At[A]-At[B]); };
    TArray<FStop> Stops={{100.,0.},{100.,0.},{100.,0.},{100.,0.}};
    int32 Next=INDEX_NONE;
    const double Alone=FQuakeBotGoals::Score(100.,2.*320.);
    // One by itself is worth what it was.
    assert(FQuakeBotRounds::Best(0,2.,0.,TConstArrayView<FStop>(Stops).Left(1),Leg,Next)==Alone && Next==INDEX_NONE);
    // With another just past it, more; and it goes on to that, not the far one.
    const double Round=FQuakeBotRounds::Best(0,2.,0.,Stops,Leg,Next);
    assert(Round>Alone && Next==2);
    // Of two about as near, the one that leads somewhere
    assert(Round>FQuakeBotRounds::Best(1,2.5,0.,Stops,Leg,Next));
    // One that's due when it gets there counts as one that's there; one that
    // isn't back for a while doesn't make the trip better.
    Stops[2].Due=4.;
    assert(FQuakeBotRounds::Best(0,2.,0.,Stops,Leg,Next)==Round);
    Stops={{100.,0.},{100.,30.}};
    assert(FQuakeBotRounds::Best(0,2.,0.,Stops,Leg,Next)==Alone && Next==INDEX_NONE);
    // Nor does one there's no way to.
    Stops={{100.,0.},{100.,0.}};
    assert(FQuakeBotRounds::Best(0,2.,0.,Stops,[](int32,int32) { return -1.; },Next)==Alone && Next==INDEX_NONE);
    // What's against going there stays against it.
    assert(FQuakeBotRounds::Best(0,2.,800.,Stops,Leg,Next)<FQuakeBotRounds::Best(0,2.,0.,Stops,Leg,Next));
    assert(FQuakeBotRounds::Best(0,-1.,0.,Stops,Leg,Next)==0. && FQuakeBotRounds::Best(7,1.,0.,Stops,Leg,Next)==0.);
}

// A room 512 wide about the item, with a way in from the west and one from the
// east, each through a gap in the middle of a wall 256 from it.
static bool Blocked(const FVector& A,const FVector& B)
{
    for (const double Wall : {-256.,256.})
    {
        if ((A.X-Wall)*(B.X-Wall)>=0.) continue;
        const double Y=A.Y+(B.Y-A.Y)*(Wall-A.X)/(B.X-A.X);
        if (FMath::Abs(Y)>40.) return true;
    }
    return false;
}

static void Posts()
{
    TArray<FQuakeBotNavigation::FNode> Nodes;
    TArray<FQuakeBotNavigation::FLink> Links;
    TArray<FVector> Places;
    for (int32 X=-448; X<=448; X+=64)
        for (int32 Y=-192; Y<=192; Y+=64) Places.Add(FVector(X,Y,0));
    TArray<uint8> Clear;
    for (const FVector& Place : Places)
    {
        FQuakeBotNavigation::FNode Node;
        Node.Origin=Place; Node.FirstLink=Links.Num();
        for (int32 I=0; I<Places.Num(); ++I)
            if (Places[I]!=Place && FVector::Dist(Places[I],Place)<=64. && !Blocked(Place,Places[I])) { FQuakeBotNavigation::FLink Link; Link.Target=I; Links.Add(Link); }
        Node.LinkCount=Links.Num()-Node.FirstLink;
        Nodes.Add(Node); Clear.Add(1);
    }
    const FVector Item(0,0,24);
    int32 Walks=0;
    bool bMayWalk=true;
    const auto Sight=[](const FVector& A,const FVector& B,bool& bSees) { bSees=!Blocked(A,B); return true; };
    const auto Walk=[&](const FVector& A,const FVector& B,bool& bWalks) { ++Walks; bWalks=bMayWalk && !Blocked(A,B); return true; };
    FQuakeBotPost::FResult Post;
    for (const double Side : {-1.,1.})
    {
        // Someone's expected from that side: it watches there, from inside and
        // off the item, where it can be back from in the time there is.
        assert(FQuakeBotPost::Plan(Nodes,Links,Clear,Item,FVector(Side,0,0),384.,Sight,Walk,Post));
        assert(Post.bFound && Post.Entrances>0 && Post.Watch.X*Side>128.);
        assert(!Blocked(Post.Stand,Item) && FVector::Dist2D(Post.Stand,Item)>=96. && !Blocked(Post.Stand,Post.Watch));
        assert(FVector::Dist(Post.Stand,Post.Watch)>=160.);
    }
    assert(FQuakeBotPost::Plan(Nodes,Links,Clear,Item,FVector::ZeroVector,130.,Sight,Walk,Post) && Post.bFound && FVector::Dist2D(Post.Stand,Item)<=130.);
    // No time to go anywhere, nowhere it can walk, or no way in
    assert(FQuakeBotPost::Plan(Nodes,Links,Clear,Item,FVector::ZeroVector,50.,Sight,Walk,Post) && !Post.bFound);
    bMayWalk=false; Walks=0;
    assert(FQuakeBotPost::Plan(Nodes,Links,Clear,Item,FVector::ZeroVector,384.,Sight,Walk,Post) && !Post.bFound && Walks>0 && Walks<=5);
    bMayWalk=true;
    assert(FQuakeBotPost::Plan(Nodes,Links,Clear,Item,FVector::ZeroVector,384.,[](const FVector&,const FVector&,bool& bSees) { return bSees=true; },Walk,Post) && !Post.bFound);
    // An error is passed on.
    assert(!FQuakeBotPost::Plan(Nodes,Links,Clear,Item,FVector::ZeroVector,384.,[](const FVector&,const FVector&,bool&) { return false; },Walk,Post));
}

int main()
{
    Rounds();
    Posts();
    puts("Bot item control tests passed");
}
