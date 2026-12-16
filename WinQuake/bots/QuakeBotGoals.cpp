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
#include "QuakeBotGoals.h"

void FQuakeBotGoals::FTourMemory::Record(const FVector& Position,float Time)
{
    if (Position.ContainsNaN() || Position.GetAbsMax()>MAX_flt || !FMath::IsFinite(Time)) return;
    if (!Entries.IsEmpty() && Time<Entries.Last().Time) Reset();
    // Standing around one spot must not read as a leg of the tour, and must
    // not push the places the bot really came from out of the memory.
    if (!Entries.IsEmpty() && FVector::DistSquared(Entries.Last().Position,Position)<96.0*96.0)
    { Entries.Last().Position=Position; Entries.Last().Time=Time; return; }
    if (Entries.Num()>=MaxEntries) Entries.RemoveAt(0);
    Entries.Add({Position,Time});
}

void FQuakeBotGoals::FTourMemory::ObserveMovement(const FVector& Position,float Time,bool bEligible)
{
    if (!FMath::IsFinite(Time) || Position.ContainsNaN() || Position.GetAbsMax()>1000000.0)
    { Motion.Reset(); MotionObservedTime=MotionAnchorTime=MotionSampleTime=-1.f; MotionDistance=0.0; bMotionAnchor=false; return; }
    if (MotionObservedTime>=0.f && Time<MotionObservedTime) Reset();
    if (MotionObservedTime>=0.f && Time-MotionObservedTime>1.f)
    { Motion.Reset(); MotionDistance=0.0; MotionSampleTime=-1.f; bMotionAnchor=false; }
    MotionObservedTime=Time;
    if (!bEligible) { bMotionAnchor=false; return; }
    if (bMotionAnchor)
    {
        const double Distance=FVector::Distance(MotionOrigin,Position),Delta=Time-MotionAnchorTime;
        if (Distance>256.0 || (Delta>0.0 && Distance/Delta>1000.0))
        { Motion.Reset(); MotionDistance=0.0; MotionSampleTime=-1.f; }
        else if (Delta>0.0) MotionDistance+=Distance;
    }
    else if (!Motion.IsEmpty() && FVector::DistSquared(Motion.Last().Position,Position)>256.0*256.0)
    { Motion.Reset(); MotionDistance=0.0; MotionSampleTime=-1.f; }
    MotionOrigin=Position; MotionAnchorTime=Time; bMotionAnchor=true;
    Motion.RemoveAll([&](const FMotion& Old) { return Time-Old.Time>Memory; });
    if (Motion.IsEmpty() || Time-MotionSampleTime>=.5f)
    {
        if (Motion.Num()>=64) Motion.RemoveAt(0);
        Motion.Add({Position,Time,MotionDistance}); MotionSampleTime=Time;
    }
}

bool FQuakeBotGoals::FTourMemory::GetHeading(float Time,FVector& Out) const
{
    Out=FVector::ZeroVector;
    if (!FMath::IsFinite(Time)) return false;
    // Where the bot has just been running is better evidence of where it
    // is going than the last leg it finished. Legs are interrupted far more
    // often than they are completed, by a fight or a better prize, so the
    // last arrival is usually many seconds and several turns old: measured
    // on three maps, half of all exploration destinations and two in five
    // item destinations lay behind the running bot, no better than chance,
    // because the heading that should have charged them was not the way it
    // was moving. Take the run over the last moment when there is one.
    if (!Motion.IsEmpty() && Time>=Motion.Last().Time && Time-Motion.Last().Time<=1.5f)
    {
        const bool bLive=bMotionAnchor && Time>=MotionAnchorTime && Time-MotionAnchorTime<=.5f;
        const FVector Now=bLive ? MotionOrigin : Motion.Last().Position;
        const float NowTime=bLive ? MotionAnchorTime : Motion.Last().Time;
        for (int32 I=Motion.Num()-1; I>=0 && NowTime-Motion[I].Time<=3.f; --I)
        {
            const FVector Run=Now-Motion[I].Position;
            if (NowTime-Motion[I].Time<.4f || Run.SizeSquared2D()<128.0*128.0) continue;
            Out=FVector(Run.X,Run.Y,0).GetSafeNormal();
            return !Out.IsNearlyZero();
        }
    }
    if (Entries.Num()<2) return false;
    const FEntry& To=Entries.Last(); const FEntry& From=Entries[Entries.Num()-2];
    const double Age=Time-To.Time;
    // A stale heading is no evidence of where the bot is going now.
    if (Age<0.0 || Age>=Memory) return false;
    Out=(To.Position-From.Position).GetSafeNormal();
    return !Out.IsNearlyZero();
}

double FQuakeBotGoals::FTourMemory::Surcharge(const FVector& From,const FVector& Position,float Time) const
{
    if (From.ContainsNaN() || Position.ContainsNaN() || From.GetAbsMax()>MAX_flt ||
        Position.GetAbsMax()>MAX_flt || !FMath::IsFinite(Time)) return 0.0;
    double Revisit=0.0;
    for (const FEntry& Entry : Entries)
    {
        const double Age=Time-Entry.Time;
        if (Age<0.0 || Age>=Memory) continue;
        const double Distance=FVector::Dist(Entry.Position,Position);
        if (Distance>=Radius) continue;
        // Full charge at the spot itself the instant it was left, fading to
        // nothing with either distance from it or the age of the visit.
        Revisit=FMath::Max(Revisit,RevisitCharge*(1.0-Distance/Radius)*(1.0-Age/Memory));
    }
    double Reversal=0.0; FVector Heading;
    if (GetHeading(Time,Heading))
    {
        const FVector Toward=(Position-From).GetSafeNormal();
        const double Onward=FVector::DotProduct(Heading,Toward);
        // Straight back the way it came costs the most; across the bot's path
        // costs nothing, so a turn into a side room stays free.
        if (!Toward.IsNearlyZero() && Onward<0.0) Reversal=ReversalCharge*-Onward;
    }
    FVector Confined; double ConfinedRadius=0;
    double Confinement=0.0;
    if (GetConfinedRegion(Time,Confined,ConfinedRadius))
    {
        const double Distance=FVector::Distance(Position,Confined);
        // An outward destination always remains available. This is a cost,
        // not a ban, so an urgent nearby resource can still justify returning.
        Confinement=3072.0*FMath::Clamp(1.0-Distance/(ConfinedRadius+256.0),0.0,1.0);
    }
    return Revisit+Reversal+Confinement;
}

bool FQuakeBotGoals::FTourMemory::GetConfinedRegion(float Time,FVector& OutCenter,double& OutRadius) const
{
    OutCenter=FVector::ZeroVector; OutRadius=0.0;
    if (!Motion.IsEmpty())
    {
        if (!FMath::IsFinite(Time) || Motion.Num()<2 || Time<Motion.Last().Time || Time-Motion.Last().Time>1.5f) return false;
        int32 First=Motion.Num()-1;
        while (First>0 && Time-Motion[First-1].Time<=Memory) --First;
        if (Motion.Last().Time-Motion[First].Time<12.f || Motion.Last().Distance-Motion[First].Distance<1024.0) return false;
        FBox Bounds(ForceInit);
        for (int32 I=First; I<Motion.Num(); ++I) Bounds+=Motion[I].Position;
        const FVector Center=Bounds.GetCenter(); double MotionRadius=0.0;
        for (int32 I=First; I<Motion.Num(); ++I) MotionRadius=FMath::Max(MotionRadius,FVector::Distance(Center,Motion[I].Position));
        if (MotionRadius>384.0) return false;
        OutCenter=Center; OutRadius=MotionRadius; return true;
    }
    if (!FMath::IsFinite(Time) || Entries.Num()<6 || Time<Entries.Last().Time || Time-Entries.Last().Time>4.f) return false;
    int32 First=Entries.Num()-1;
    while (First>0 && Time-Entries[First-1].Time<=Memory) --First;
    const int32 Count=Entries.Num()-First;
    if (Count<6 || Entries.Last().Time-Entries[First].Time<12.f) return false;
    FBox Bounds(ForceInit); double Travel=0.0;
    for (int32 I=First; I<Entries.Num(); ++I)
    {
        Bounds+=Entries[I].Position;
        if (I>First) Travel+=FVector::Distance(Entries[I-1].Position,Entries[I].Position);
    }
    const FVector Center=Bounds.GetCenter(); double RadiusValue=0.0;
    for (int32 I=First; I<Entries.Num(); ++I) RadiusValue=FMath::Max(RadiusValue,FVector::Distance(Center,Entries[I].Position));
    if (RadiusValue>384.0 || Travel<1024.0) return false;
    OutCenter=Center; OutRadius=RadiusValue;
    return true;
}

void FQuakeBotGoals::FAvoidedItems::Mark(int32 Entity,uint64 Generation,float Time)
{
    if (Entity>0 && Generation>0 && FMath::IsFinite(Time)) Entries.Add(Entity,{Generation,Time+10.f});
}

bool FQuakeBotGoals::FAvoidedItems::Contains(int32 Entity,uint64 Generation,float Time)
{
    const FEntry* Entry=Entries.Find(Entity);
    if (!Entry) return false;
    if (Entry->Generation!=Generation || !FMath::IsFinite(Time) || Time>=Entry->RetryAt)
    { Entries.Remove(Entity); return false; }
    return true;
}

double FQuakeBotGoals::ItemWeight(const FString& ClassName,const FInventory& I)
{
    if (ClassName==TEXT("item_health")) return I.Health<40 ? 180 : I.Health<75 ? 110 : I.Health<100 ? 35 : 0;
    if (ClassName.StartsWith(TEXT("item_armor"))) return I.Armor<50 ? 110 : I.Armor<100 ? 55 : 0;
    if (ClassName==TEXT("item_shells")) return I.Shells<10 ? 100 : I.Shells<30 ? 40 : 0;
    if (ClassName==TEXT("item_spikes")) return I.Nails<25 ? 65 : I.Nails<75 ? 25 : 0;
    if (ClassName==TEXT("item_rockets")) return I.Rockets<5 ? 90 : I.Rockets<20 ? 35 : 0;
    if (ClassName==TEXT("item_cells")) return I.Cells<10 ? 80 : I.Cells<30 ? 30 : 0;
    if (ClassName==TEXT("weapon_supershotgun")) return (I.Items&2u) ? 0 : 70;
    if (ClassName==TEXT("weapon_nailgun")) return (I.Items&4u) ? 0 : 55;
    if (ClassName==TEXT("weapon_supernailgun")) return (I.Items&8u) ? 0 : 85;
    if (ClassName==TEXT("weapon_grenadelauncher")) return (I.Items&16u) ? 0 : 45;
    if (ClassName==TEXT("weapon_rocketlauncher")) return (I.Items&32u) ? 0 : 140;
    if (ClassName==TEXT("weapon_lightning")) return (I.Items&64u) ? 0 : 120;
    if (ClassName.StartsWith(TEXT("item_artifact_"))) return 90;
    return 0;
}

double FQuakeBotGoals::BackpackWeight(const FInventory& I,const FInventory& Pack)
{
    double Weight=0;
    const auto Ammo=[&](const TCHAR* Name,float Have,float Found,float Limit) {
        if (Found>0.f && Have<Limit) Weight=FMath::Max(Weight,FMath::Max(ItemWeight(Name,I),10.0));
    };
    Ammo(TEXT("item_shells"),I.Shells,Pack.Shells,100.f);
    Ammo(TEXT("item_spikes"),I.Nails,Pack.Nails,200.f);
    Ammo(TEXT("item_rockets"),I.Rockets,Pack.Rockets,100.f);
    Ammo(TEXT("item_cells"),I.Cells,Pack.Cells,100.f);
    struct FWeapon { uint32 Flag; const TCHAR* Name; };
    const FWeapon Weapons[]={{2u,TEXT("weapon_supershotgun")},{4u,TEXT("weapon_nailgun")},
        {8u,TEXT("weapon_supernailgun")},{16u,TEXT("weapon_grenadelauncher")},
        {32u,TEXT("weapon_rocketlauncher")},{64u,TEXT("weapon_lightning")}};
    for (const FWeapon& Weapon : Weapons)
        if (Pack.Items&Weapon.Flag) Weight=FMath::Max(Weight,ItemWeight(Weapon.Name,I));
    return Weight;
}

double FQuakeBotGoals::ItemWeight(const FString& ClassName,const FInventory& I,const FPickupInfo& Pickup,float Preference)
{
    if (!FMath::IsFinite(Preference)) Preference=.5f;
    Preference=FMath::Clamp(Preference,0.f,1.f);
    const double Survival=1.2-.4*Preference,Equipment=.85+.3*Preference;
    if (ClassName==TEXT("item_health"))
    {
        const double Limit=Pickup.bMegaHealth ? 250.0 : FMath::Max(1.0,double(I.MaxHealth));
        const double Gain=FMath::Min(FMath::Max(0.0,double(Pickup.Amount)),FMath::Max(0.0,Limit-I.Health));
        if (Gain<=0.0) return 0.0;
        const double Urgency=I.Health<40 ? 180.0 : I.Health<75 ? 110.0 : 35.0;
        const double Weight=(Urgency*FMath::Min(Gain/25.0,1.5)+(Pickup.bMegaHealth ? Gain*.4 : 0.0))*Survival;
        return Weight+(Pickup.bMegaHealth && Pickup.bContested ? 60.0 : 0.0);
    }
    if (ClassName.StartsWith(TEXT("item_armor")))
    {
        // Stock armor_touch compares absorption times capacity, including
        // when a smaller quantity of better armor replaces a larger one.
        const double Existing=FMath::Max(0.0,double(I.Armor))*FMath::Clamp(double(I.ArmorType),0.0,.8);
        const double Offered=FMath::Max(0.0,double(Pickup.Armor))*FMath::Clamp(double(Pickup.ArmorType),0.0,.8);
        const double Gain=Offered-Existing;
        if (Gain<=0.0) return 0.0;
        // Contested, it is worth both what the bot gains and what its
        // opponent would have.
        return 110.0*FMath::Min(Gain/60.0,2.0)*Survival+(Pickup.bContested ? 55.0*FMath::Min(Offered/60.0,2.0) : 0.0);
    }
    uint32 Compatible=0; double Have=0,Capacity=0,Reserve=0,Base=0,NormalAmount=0;
    if (ClassName==TEXT("item_shells")) { Compatible=1u|2u; Have=I.Shells; Capacity=100; Reserve=30; Base=100; NormalAmount=20; }
    else if (ClassName==TEXT("item_spikes")) { Compatible=4u|8u; Have=I.Nails; Capacity=200; Reserve=75; Base=65; NormalAmount=25; }
    else if (ClassName==TEXT("item_rockets")) { Compatible=16u|32u; Have=I.Rockets; Capacity=100; Reserve=20; Base=90; NormalAmount=5; }
    else if (ClassName==TEXT("item_cells")) { Compatible=64u; Have=I.Cells; Capacity=100; Reserve=30; Base=80; NormalAmount=6; }
    if (Compatible)
    {
        if (!(I.Items&Compatible) || (Compatible==64u && I.WaterLevel>=2.f)) return 0.0;
        const double Gain=FMath::Min(FMath::Max(0.0,double(Pickup.Amount)),FMath::Max(0.0,Capacity-Have));
        const double Need=FMath::Clamp((Reserve-Have)/Reserve,0.0,1.0);
        return (15.0+(Base-15.0)*Need)*FMath::Min(Gain/NormalAmount,2.0)*Equipment;
    }
    uint32 Powerup=0; double PowerupValue=0;
    if (ClassName==TEXT("item_artifact_super_damage")) { Powerup=1u<<22; PowerupValue=140.0*Equipment; }
    else if (ClassName==TEXT("item_artifact_invulnerability")) { Powerup=1u<<20; PowerupValue=150.0*Survival; }
    else if (ClassName==TEXT("item_artifact_invisibility")) { Powerup=1u<<19; PowerupValue=95.0; }
    else if (ClassName==TEXT("item_artifact_envirosuit")) { Powerup=1u<<21; PowerupValue=I.WaterLevel>0.f ? 100.0 : 35.0; }
    if (Powerup) return (I.Items&Powerup) ? 0.0 : PowerupValue;
    return ClassName.StartsWith(TEXT("weapon_")) ? ItemWeight(ClassName,I)*Equipment : 0.0;
}

double FQuakeBotGoals::BackpackWeight(const FInventory& I,const FInventory& Pack,float Preference)
{
    FInventory Equipped=I; Equipped.Items|=Pack.Items;
    double Weight=0.0;
    const auto Ammo=[&](const TCHAR* ClassName,float Amount) {
        FPickupInfo Pickup; Pickup.Amount=Amount;
        Weight=FMath::Max(Weight,ItemWeight(ClassName,Equipped,Pickup,Preference));
    };
    Ammo(TEXT("item_shells"),Pack.Shells); Ammo(TEXT("item_spikes"),Pack.Nails);
    Ammo(TEXT("item_rockets"),Pack.Rockets); Ammo(TEXT("item_cells"),Pack.Cells);
    const struct { uint32 Bit; const TCHAR* Class; } Weapons[]={
        {2u,TEXT("weapon_supershotgun")},{4u,TEXT("weapon_nailgun")},{8u,TEXT("weapon_supernailgun")},
        {16u,TEXT("weapon_grenadelauncher")},{32u,TEXT("weapon_rocketlauncher")},{64u,TEXT("weapon_lightning")}};
    for (const auto& Weapon : Weapons)
        if (Pack.Items&Weapon.Bit) Weight=FMath::Max(Weight,ItemWeight(Weapon.Class,I,FPickupInfo(),Preference));
    return Weight;
}
