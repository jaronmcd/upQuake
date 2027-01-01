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

/** Coarse original-Quake item desirability. Zero means no useful pickup. */
struct FQuakeBotGoals
{
    struct FInventory
    {
        float Health=100, Armor=0, Shells=0, Nails=0, Rockets=0, Cells=0;
        uint32 Items=0;
        float MaxHealth=100,ArmorType=0,WaterLevel=0;
    };
    struct FPickupInfo
    {
        float Amount=0,Armor=0,ArmorType=0;
        bool bMegaHealth=false;
        // In deathmatch, armour or megahealth the bot takes is not its
        // opponent's to take, which is worth something even when the bot
        // itself gains little.
        bool bContested=false;
    };
    static double ItemWeight(const FString& ClassName,const FInventory& Inventory);
    // Value the gain actually accepted by the stock touch, rather than just
    // its classname. Preference 0..1 ranges from cautious to aggressive.
    static double ItemWeight(const FString& ClassName,const FInventory& Inventory,const FPickupInfo& Pickup,float Preference=.5f);
    // A dropped backpack carries its own ammunition and weapon. Value only what this bot can use.
    static double BackpackWeight(const FInventory& Inventory,const FInventory& Contents);
    static double BackpackWeight(const FInventory& Inventory,const FInventory& Contents,float Preference);
    // Value per unit of travel. The offset decides how much nearness outranks
    // worth: a small one turns every plan into a hop to the closest box, and
    // a near-full health top-off then outbids a rocket launcher across the map.
    static constexpr double TravelOffset=512.0;
    static double Score(double Weight,double Distance)
    {
        return (Weight>0 && FMath::IsFinite(Distance) && Distance>=0) ? Weight/(TravelOffset+Distance) : 0.0;
    }
    // Below the worth of a spare weapon a short walk away, touring the map for
    // a better prize beats fetching the pickup. Walking 285 units for one point
    // of health clears nothing; a rocket launcher still justifies 2600.
    static double MinimumScore() { return Score(45.0,TravelOffset); }
    // Where this bot has been and which way it was going. A destination back
    // down the corridor it just walked, or on ground it just left, reads as
    // farther off than it is. Without that, two pickups a short walk apart
    // trade places as the best goal and the bot paces between them, and a
    // route that ends mid-corridor is as likely to turn round as go on.
    struct FTourMemory
    {
        static constexpr float Memory=20.f;
        static constexpr double Radius=512.0,RevisitCharge=1024.0,ReversalCharge=1536.0;
        void Record(const FVector& Position,float Time);
        // Actual ordinary ground movement, independent of route completion.
        // Ineligible actions break the distance anchor without erasing history.
        void ObserveMovement(const FVector& Position,float Time,bool bEligible);
        // The way the bot has just been running, or failing that the way it
        // came in on its last completed leg, if that is recent.
        bool GetHeading(float Time,FVector& Out) const;
        // Extra travel to charge a destination for doubling back. From is where
        // the bot stands now; the charge is in units, so worth can still buy it.
        double Surcharge(const FVector& From,const FVector& Position,float Time) const;
        // Several completed legs without leaving a small region. Stationary
        // waiting is not evidence; callers can choose an outward investigation.
        bool GetConfinedRegion(float Time,FVector& OutCenter,double& OutRadius) const;
        void Reset()
        {
            Entries.Reset(); Motion.Reset(); MotionObservedTime=MotionAnchorTime=MotionSampleTime=-1.f;
            MotionDistance=0.0; bMotionAnchor=false; MotionOrigin=FVector::ZeroVector;
        }
    private:
        struct FEntry { FVector Position=FVector::ZeroVector; float Time=0; };
        static constexpr int32 MaxEntries=32;
        // Oldest first, so the last entries describe the current heading.
        TArray<FEntry,TInlineAllocator<MaxEntries>> Entries;
        struct FMotion { FVector Position=FVector::ZeroVector; float Time=0.f; double Distance=0.0; };
        TArray<FMotion,TInlineAllocator<64>> Motion;
        FVector MotionOrigin=FVector::ZeroVector;
        float MotionObservedTime=-1.f,MotionAnchorTime=-1.f,MotionSampleTime=-1.f;
        double MotionDistance=0.0;
        bool bMotionAnchor=false;
    };
    // Temporarily skip an item whose route stopped making progress. A reused
    // edict is a different goal and must not inherit the previous cooldown.
    struct FAvoidedItems
    {
        void Mark(int32 Entity,uint64 Generation,float Time);
        bool Contains(int32 Entity,uint64 Generation,float Time);
        void Clear(int32 Entity) { Entries.Remove(Entity); }
    private:
        struct FEntry { uint64 Generation=0; float RetryAt=0; };
        TMap<int32,FEntry> Entries;
    };
};
