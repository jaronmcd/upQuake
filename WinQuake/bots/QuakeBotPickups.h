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

class FQuakeCServer;
class FQuakeCHullTrace;
class FQuakeBotNavigator;

// Shared pickup perception and bounded route valuation for main goals and detours.
struct FQuakeBotPickups
{
    // What another game's map has and Quake has nothing like: Quake II's or
    // III's players alone can take it.
    static bool IsNative(const FString& Class) { return Class==TEXT("q2_pickup") || Class==TEXT("q3_pickup"); }
    static bool IsPickup(const FString& Class)
    { return Class.StartsWith(TEXT("item_")) || Class.StartsWith(TEXT("weapon_")) || IsNative(Class); }

    // How long before it's back an item is worth setting out for
    static constexpr float Soon=15.f;
    struct FObservedItem
    {
        int32 Entity=INDEX_NONE;
        uint64 Generation=0;
        FString ClassName;
        FVector Position=FVector::ZeroVector;
        FQuakeBotGoals::FPickupInfo Pickup;
        int32 TouchFunction=0;
        // Until it's back: at most, whoever of those playing took it, and
        // after one of Quake's own players did.
        float RespawnDelay=0.f,QuakeDelay=0.f,AvailableAt=0.f;
    };
    // Knowledge of a disappearance requires a visible previously-seen item.
    // No global respawn clock or hidden entity schedule is consulted.
    class FItemMemory
    {
    public:
        void Reset();
        void ObservePresent(const FObservedItem& Item,float Time);
        void ObserveMissing(int32 Entity,uint64 Generation,float Time,bool bNativeRegen);
        void ObserveHealth(int32 Client,float Time,float Excess);
        // A pickup heard where a remembered item of that kind stands starts its
        // respawn clock, as a player times an item by its sound. items.qc plays
        // the sound from the player who took it, so the item is the nearest one
        // of that kind within a player's reach of the sound. It's back when it is
        // for the taker's game, which the sound tells. False when the sound
        // is no pickup or no remembered item matches.
        bool ObserveHeardPickup(const FString& Sample,const FVector& Origin,float Time,
            int32 Rival=INDEX_NONE,uint64 RivalGeneration=0,const FVector& Approach=FVector::ZeroVector,int32 Taker=INDEX_NONE,int32* OutItem=nullptr);
        bool Contested(int32 Entity,uint64 Generation,float Time,FVector* Watch=nullptr) const;
        static bool PickupSoundMatches(const FString& Sample,const FString& ClassName);
        bool GetExpectedAvailability(int32 Entity,uint64 Generation,float Time,float& OutAvailableAt) const;
        bool GetObservedItem(int32 Entity,uint64 Generation,FObservedItem& Out) const;
        // Out of sight, a timed item is believed there unless it was seen gone
        // or heard taken and its respawn has not come yet.
        bool BelievedPresent(int32 Entity,uint64 Generation,float Time) const;
        void GetPredictions(float Time,TArray<FObservedItem>& Out,float Ahead=Soon) const;
    private:
        friend struct FQuakeBotPickups;
        struct FEntry
        {
            FObservedItem Item;
            float LastSeen=0.f,LastPresent=-1000.f,MissingSince=-1.f,LastRivalPickup=-1000.f,TakenDelay=0.f;
            int32 Rival=INDEX_NONE;
            int32 MegaOwner=INDEX_NONE;
            uint64 RivalGeneration=0;
            FVector Approach=FVector::ZeroVector;
            bool bReturns=false;
        };
        static constexpr int32 Maximum=128;
        TArray<FEntry> Entries;
        FQuakeCServer* Owner=nullptr;
        const FQuakeCHullTrace* World=nullptr;
        uint64 WorldRevision=0,ClientGeneration=0;
        int32 ClientEntity=0;
        float LastTime=-1.f;
        bool bTrackingMega=false;
    };
    struct FCandidate
    {
        FVector Position=FVector::ZeroVector;
        double Weight=0,Score=0;
        int32 Entity=INDEX_NONE;
        uint64 Generation=0;
        bool bRocketGoal=false,bWorthwhile=false,bVerifiedRoute=false,bPredicted=false;
        // Armour, megahealth, a powerup or a weapon the bot lacks: what
        // players route between.
        bool bMajor=false,bContestedRoute=false,bVisibleShard=false;
        float AvailableAt=0.f;
        double Travel=0,Surcharge=0;	// seconds by a verified route, and what going back over old ground adds to it
        int32 RoundNext=INDEX_NONE;	// what it goes on to, on a round
    };
    static double ShardBonus(const FVector& Origin,const FCandidate& Item,TConstArrayView<FCandidate> Candidates);
    static bool Gather(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,
        const FVector& Origin,const FVector& View,const FVector& Angles,float FieldOfView,float Time,
        FQuakeBotGoals::FAvoidedItems& Avoided,const FQuakeBotGoals::FTourMemory& Tour,
        TArray<FCandidate>& Out,FString& Error,double Radius=TNumericLimits<double>::Max(),
        FQuakeBotGoals::FInventory* OutInventory=nullptr,FItemMemory* Memory=nullptr,float Preference=.5f,float TimingScale=1.f,
        float Ahead=Soon);
    // Whether the bot believes a map pickup is there. What it can see decides,
    // and is remembered; out of sight, a timed pickup is believed there unless
    // the bot saw it gone or heard it taken and its respawn has not come. A
    // player knows where a map's items stand, not who took one behind a wall.
    // Untimed pickups, and every pickup outside deathmatch 1, keep the live state.
    static bool Believe(FQuakeCServer& Server,const FQuakeCHullTrace& Trace,int32 Client,const FVector& Eye,
        const FVector& Angles,float FieldOfView,float Time,int32 Entity,uint64 Generation,FItemMemory* Memory,
        bool& bOutPresent,FString& Error);
    // WaitPrice is what a second's wait at a big item costs, a second's walk
    // being 1: less for someone who holds the room meanwhile, and to whom
    // it's no matter that they have just been there.
    static void RankRoutes(const FQuakeBotNavigator& Navigator,const FQuakeCHullTrace& Trace,
        const FVector& Origin,const FQuakeBotGoals::FTourMemory& Tour,float Time,TArray<FCandidate>& Candidates,double WaitPrice=1.0);
};
