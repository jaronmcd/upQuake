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

// One observer's evidence about one player, scoped to a client generation.
// Positions come only from visible samples. Never join runs across a gap.
struct FQuakeBotOpponent
{
    uint64 Generation=0;
    float Seen=-1000.f,RunStart=-1000.f,LastShot=-1000.f;
    float LastWound=-1000.f,LastRail=-1000.f;
    FVector Position=FVector::ZeroVector,Anchor=FVector::ZeroVector;
    float Rush=0.f,Weave=0.f,Lightning=0.f,Rockets=0.f;
    struct FLeg
    {
        FVector From,To;
        float Time;
        int32 Visits;
    };
    TArray<FLeg> Legs;

    void Observe(const FVector& Here,const FVector& Observer,float Time,float Turn)
    {
        const float Delta=Time-Seen;
        if (Delta<0.f || Delta>30.f) Rush=Weave=0.f;
        if (Delta<=0.f || Delta>.3f || FVector::Dist(Position,Here)>Delta*600.+16.)
        {
            Anchor=Here; RunStart=Time;
        }
        else
        {
            const double Closing=FVector::DotProduct(Here-Position,(Observer-Position).GetSafeNormal2D())/Delta;
            const float Mix=FMath::Min(.15f,Delta*.55f);
            Rush+=Mix*((Closing>130. ? 1.f : 0.f)-Rush);
            Weave+=Mix*(Turn-Weave);
            if (Time-RunStart>1.6f) { Anchor=Here; RunStart=Time; }
            if (FVector::Dist2D(Here,Anchor)>=160.)
            {
                const FVector Way=(Here-Anchor).GetSafeNormal2D();
                FLeg* Match=Legs.FindByPredicate([&](const FLeg& Leg) {
                    return FVector::Dist(Anchor,Leg.From)<112. && FVector::DotProduct(Way,(Leg.To-Leg.From).GetSafeNormal2D())>.7;
                });
                if (!Match)
                {
                    if (Legs.Num()>=24) Legs.RemoveAt(0);
                    Legs.Add({Anchor,Here,Time,1});
                }
                else if (Time-Match->Time>=3.f)
                {
                    const int32 Visits=Time-Match->Time>75.f ? 1 : FMath::Min(4,Match->Visits+1);
                    *Match={Anchor,Here,Time,Visits};
                }
                Anchor=Here; RunStart=Time;
            }
        }
        Position=Here; Seen=Time;
    }

    bool MatchesSound(const FVector& Source,float Time) const
    {
        return FMath::Abs(Seen-Time)<=.35f && FVector::Dist(Position,Source)<=128.;
    }

    // Only after hearing and matching the source to a recent sighting.
    // Quake II and III replace the pain sound according to health. An
    // ordinary Quake grunt says nothing about how much health is left.
    bool Hear(const FString& Sample,float Time)
    {
        if (Sample.StartsWith(TEXT("player/male/pain")) || Sample.StartsWith(TEXT("player/sarge/pain")))
        {
            LastWound=Sample.Contains(TEXT("/pain25_")) || Sample.Contains(TEXT("/pain50_")) ? Time : -1000.f;
        }
        else if (Sample==TEXT("items/health1.wav") || Sample==TEXT("items/r_item2.wav") || Sample==TEXT("items/armor1.wav"))
            LastWound=-1000.f;
        else if (Sample==TEXT("weapons/railgf1a.wav") || Sample==TEXT("weapons/railgun/railgf1a.wav"))
        {
            LastRail=Time;
            return true;
        }
        else
        {
            const bool bBeam=Sample==TEXT("weapons/lhit.wav") || Sample==TEXT("weapons/lightning/lg_fire.wav");
            if (!bBeam && Sample!=TEXT("weapons/sgun1.wav") && Sample!=TEXT("weapons/rocklf1a.wav") &&
                Sample!=TEXT("weapons/rocket/rocklf1a.wav")) return false;
            Shot(bBeam,Time);
            return true;
        }
        return false;
    }

    bool SoundsWounded(float Time) const { return Time>=LastWound && Time-LastWound<1.5f; }
    // A short opportunity even against Haste. No access to their weapon timer.
    bool JustRailed(float Time) const { return Time>=LastRail && Time-LastRail<.85f; }

    void Shot(bool bLightning,float Time)
    {
        // Count bursts, so sustained lightning does not swamp single rockets.
        if (Time-LastShot<.55f) return;
        const float Keep=FMath::Exp(-(Time-LastShot)/22.f);
        Lightning=Lightning*Keep+(bLightning ? 1.f : 0.f);
        Rockets=Rockets*Keep+(bLightning ? 0.f : 1.f);
        LastShot=Time;
    }

    float WeaponBias(float Time) const
    {
        if (Time<LastShot || Time-LastShot>30.f) return 0.f;
        return (Lightning-Rockets)/(2.f+Lightning+Rockets)*FMath::Exp(-(Time-LastShot)/15.f);
    }

    // A recent approach is a weaker clue than a repeat on the item clock.
    // Only credit runs that closed the distance on this floor.
    float Approach(const FVector& Spot,float Time,FVector& Watch) const
    {
        float Best=0.f;
        for (const FLeg& Leg : Legs)
        {
            const float Age=Time-Leg.Time;
            if (Age<0.f || Age>(Leg.Visits>=2 ? 55.f : 12.f) || FMath::Abs(Leg.To.Z-Spot.Z)>56.) continue;
            const double End=FVector::Dist2D(Leg.To,Spot);
            if (End>144. || FVector::Dist2D(Leg.From,Spot)<End+96.) continue;
            const float Value=(Leg.Visits>=2 ? .35f : .2f)*(1.f-Age/(Leg.Visits>=2 ? 80.f : 20.f));
            if (Value>Best) { Best=Value; Watch=(Leg.From-Spot).GetSafeNormal2D(); }
        }
        return Best;
    }

    // Continue a familiar run through a junction. The navigator validates
    // the guess, and an unfamiliar approach gets the normal pursuit logic.
    bool Intercept(const FVector& Here,const FVector& Motion,float Time,FVector& Target) const
    {
        if (Motion.Size2D()<100. || Time<Seen || Time-Seen>2.f) return false;
        const FVector Way=Motion.GetSafeNormal2D();
        double Best=0.;
        for (const FLeg& Leg : Legs)
        {
            const double Distance=FVector::Dist(Here,Leg.From);
            if (Time-Leg.Time>75.f || Distance>192. || FMath::Abs(Here.Z-Leg.From.Z)>64.) continue;
            // A second approach can be recognized before the player reaches
            // the end of the earlier run. Require close agreement in that case.
            if (Leg.Visits<2 && (Seen-Leg.Time<3.f || Distance>128. ||
                FVector::DotProduct(Way,(Leg.To-Leg.From).GetSafeNormal2D())<.8)) continue;
            if (FVector::DotProduct(Way,Leg.To-Here)<96.) continue;
            const double Score=Leg.Visits/(96.+Distance);
            if (Score>Best) { Best=Score; Target=Leg.To; }
        }
        return Best>0.;
    }
};
