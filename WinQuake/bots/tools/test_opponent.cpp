// Copyright (C) 2026 the upQuake developers
// Licensed under GPL version 2 or later. See LICENSE.
#include "QuakeBotOpponent.h"
#include "QuakeBotPickups.h"
#include "QuakeCHost.h"
#include <cassert>

// The clock tests have no server. Fail if they consult live entity data.
uint64 FQuakeCEntityHost::GetEntityGeneration(int32) const { assert(false); return 0; }

int main()
{
    FQuakeBotOpponent Rival;
    const FVector Observer(600,0,24),Start(0,0,24),End(180,0,24);
    FVector Watch,Target;
    for (int I=0; I<=6; ++I)
        Rival.Observe(FVector(I*30,0,24),Observer,I*.1f,.6f);
    assert(Rival.Rush>0 && Rival.Weave>0 && Rival.Legs.Num()==1);
    assert(Rival.MatchesSound(End,.5f) && !Rival.MatchesSound(End,2.f));
    assert(!Rival.MatchesSound(Start,.5f));
    assert(Rival.Approach(End,1,Watch)>0 && Watch.X<0);
    assert(!Rival.Approach(Start,1,Watch) && !Rival.Approach(End+FVector(0,0,128),1,Watch));
    assert(!Rival.Approach(End,15,Watch));
    Rival.Observe(Start,Observer,5.f,.1f);
    assert(Rival.Legs.Num()==1); // no imaginary return across a gap
    assert(Rival.Intercept(Start,FVector(250,0,0),5.1f,Target) && Target.Equals(End,1.));
    assert(!Rival.Intercept(Start,FVector(-250,0,0),5.1f,Target));
    assert(!Rival.Intercept(Start,FVector(250,0,0),8.f,Target));
    for (int I=1; I<=6; ++I)
        Rival.Observe(FVector(I*30,0,24),Observer,5.f+I*.1f,.6f);
    assert(Rival.Legs.Num()==1 && Rival.Legs[0].Visits==2);
    assert(Rival.Approach(End,25,Watch)>0 && !Rival.Approach(End,65,Watch));
    Rival.Shot(true,6);
    Rival.Shot(true,6.1f);
    assert(Rival.Lightning==1.f && Rival.WeaponBias(7)>0);
    Rival.Shot(false,9);
    assert(Rival.WeaponBias(9)<0 && Rival.WeaponBias(40)==0);

    FQuakeBotPickups::FItemMemory Items;
    FQuakeBotPickups::FObservedItem Armor;
    Armor.Entity=24; Armor.Generation=12; Armor.ClassName=TEXT("item_armorInv");
    Armor.RespawnDelay=20;
    Items.ObservePresent(Armor,1);
    const auto Take=[&](float Time,int Slot,uint64 Generation) {
        assert(Items.ObserveHeardPickup(TEXT("items/armor1.wav"),Start,Time,Slot,Generation,FVector(-1,0,0)));
    };
    Take(2,3,123);
    assert(!Items.Contested(24,12,20));
    Items.ObservePresent(Armor,22);
    Take(23,3,123);
    assert(Items.Contested(24,12,41,&Watch) && Watch.X<0);
    assert(!Items.Contested(24,12,50));
    Take(44,3,124);
    assert(!Items.Contested(24,12,62)); // same slot, new player
    Take(65,INDEX_NONE,0);
    Take(86,INDEX_NONE,0);
    assert(!Items.Contested(24,12,105));
    Take(107,3,124);
    Take(151,3,124);
    assert(!Items.Contested(24,12,168)); // missed a cycle
    Take(171,3,124);
    assert(Items.Contested(24,12,188));
    Armor.Generation=13;
    Items.ObservePresent(Armor,191);
    assert(!Items.Contested(24,13,191) && !Items.Contested(24,12,191));
    Items.Reset();
    assert(!Items.ObserveHeardPickup(TEXT("items/armor1.wav"),Start,106,3,124));
}
