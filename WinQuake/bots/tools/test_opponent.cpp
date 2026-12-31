// Copyright (C) 2026 the upQuake developers
// Licensed under GPL version 2 or later. See LICENSE.
#include "QuakeBotOpponent.h"
#include "QuakeBotPickups.h"
#include "QuakeCHost.h"
#include <cassert>

// The clock tests have no server. Fail if they consult live entity data.
uint64 FQuakeCEntityHost::GetEntityGeneration(int32) const { assert(false); return 0; }

// Three players, one of each game, and an armor that's back after 20, 22 and
// 25 seconds.
extern "C" int BotSV_PlayerGame(int Entity) { return Entity==4 ? 2 : Entity==5 ? 3 : 0; }
extern "C" float BotSV_ItemRespawn(int Item,int Game)
{
    if (Item==31) return Game==2 ? 20.f : Game==3 ? 35.f : 0.f;
    return Game==2 ? 22.f : Game==3 ? 25.f : 0.f;
}
extern "C" int BotSV_ItemSounds(int Item,const char* Sample)
{
    return (Item==30 && FString(Sample)==TEXT("items/haste.wav")) ||
        (Item==31 && FString(Sample)==TEXT("items/r_item2.wav"));
}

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

    // Who took it says when it's back; out of sight and earshot, the longest.
    const auto Back=[&](int Taker,float Seen,float Heard) {
        FQuakeBotPickups::FItemMemory Mixed;
        FQuakeBotPickups::FObservedItem Item=Armor;
        Item.RespawnDelay=25; Item.QuakeDelay=20;
        Mixed.ObservePresent(Item,10);
        if (Seen>0) Mixed.ObserveMissing(24,13,Seen,true);
        if (Heard>0) assert(Mixed.ObserveHeardPickup(TEXT("items/armor1.wav"),Start,Heard,INDEX_NONE,0,FVector::ZeroVector,Taker));
        FQuakeBotPickups::FObservedItem Out;
        assert(Mixed.GetObservedItem(24,13,Out));
        assert(!Mixed.BelievedPresent(24,13,Out.AvailableAt-.1f) && Mixed.BelievedPresent(24,13,Out.AvailableAt+.1f));
        return Out.AvailableAt;
    };
    assert(Back(0,11,0)==36.f);
    assert(Back(3,0,11)==31.f && Back(4,0,11)==33.f && Back(5,0,11)==36.f);
    // Seen gone first, and the sound of it understood after
    assert(Back(3,11.1f,11)==31.f && Back(4,11.1f,11)==33.f && Back(5,11.1f,11)==36.f);
    // What Quake has nothing like is known by its own game's sound
    FQuakeBotPickups::FItemMemory Native;
    FQuakeBotPickups::FObservedItem Haste;
    Haste.Entity=30; Haste.Generation=1; Haste.ClassName=TEXT("q3_pickup"); Haste.RespawnDelay=120;
    Native.ObservePresent(Haste,1);
    assert(!Native.ObserveHeardPickup(TEXT("items/armor1.wav"),Start,2,INDEX_NONE,0,FVector::ZeroVector,5));
    assert(Native.ObserveHeardPickup(TEXT("items/haste.wav"),Start,2,INDEX_NONE,0,FVector::ZeroVector,5));

    FQuakeBotPickups::FObservedItem Mega;
    Mega.Entity=31; Mega.Generation=1; Mega.ClassName=TEXT("item_health");
    Mega.RespawnDelay=125; Mega.Pickup.bMegaHealth=true;
    const auto TookMega=[&](int Client) {
        Native.ObservePresent(Mega,10);
        Native.ObserveMissing(31,1,11.1f,false);
        assert(!Native.ObserveHeardPickup(TEXT("items/health1.wav"),Start,11,INDEX_NONE,0,FVector::ZeroVector,Client));
        assert(Native.ObserveHeardPickup(TEXT("items/r_item2.wav"),Start,11,INDEX_NONE,0,FVector::ZeroVector,Client));
    };
    const auto Due=[&]() {
        FQuakeBotPickups::FObservedItem Seen;
        assert(Native.GetObservedItem(31,1,Seen));
        return Seen.AvailableAt;
    };
    TookMega(4);
    Native.ObserveHealth(4,12,70);
    assert(Due()==106.f); // 11 + 5 + 70 + 20
    Native.ObserveHealth(4,18.5f,10);
    assert(Due()==49.f);
    Native.ObserveHealth(4,19.5f,-25);
    assert(Due()==40.f);
    Native.ObserveHealth(4,23,60);
    assert(Due()==40.f);
    TookMega(4);
    Native.ObserveHealth(5,14,-50);
    assert(Due()==136.f);
    TookMega(5);
    Native.ObserveHealth(5,14,100);
    assert(Due()==46.f);

    TArray<FQuakeBotPickups::FCandidate> Row;
    for (int I=0; I<3; ++I)
    {
        auto& Shard=Row.AddDefaulted_GetRef();
        Shard.Entity=41+I; Shard.bVisibleShard=true; Shard.Position=FVector(I*48,0,0);
    }
    const FVector From(-128,0,0);
    const auto Bonus=[&](int I) { return FQuakeBotPickups::ShardBonus(From,Row[I],Row); };
    assert(Bonus(2)>Bonus(1) && Bonus(1)>Bonus(0) && Bonus(0)>0);
    Row[2].Position.Z=64;
    assert(!Bonus(0));
    Row[2].Position.Z=0; Row[2].bVisibleShard=false;
    assert(!Bonus(0));
}
