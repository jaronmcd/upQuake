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
#include "../sv_bots.h"

// One observer's evidence about one player, scoped to a client generation.
// Positions come only from visible samples. Never join runs across a gap.
struct FQuakeBotOpponent
{
    uint64 Generation=0;
    float Seen=-1000.f,RunStart=-1000.f,LastShot=-1000.f;
    float LastWound=-1000.f,ReloadUntil=-1000.f;
    // The last sparks seen from its power armor, and what glowed on it (BOTPOWER_*) when.
    float LastSparks=-1000.f,PowersSeen=-1000.f;
    bool bShield=false;
    int32 Powers=0;
    // What it has seen but not yet taken in: sparks, and since when each
    // powerup has looked different from what it knows.
    float LookedSince=-1000.f,LookedLast=-1000.f,LookedBefore=-1000.f,SparksAt=-1000.f,FlashAt=-1000.f,Changed[4]={-1.f,-1.f,-1.f,-1.f};
    bool bSparksPending=false,bSparksShield=false,bWatching=false;
    FVector Position=FVector::ZeroVector,Anchor=FVector::ZeroVector;
    float Rush=0.f,Weave=0.f,Lightning=0.f,Rockets=0.f;
    struct FLeg
    {
        FVector From,To;
        float Time;
        int32 Visits;
    };
    TArray<FLeg> Legs;
    // Where it's been the last second and a half in sight, oldest first
    struct FSpot { FVector At; float Time; };
    TArray<FSpot> Trail;

    // Which way it's been getting, taken over that long: someone strafing
    // goes fast and gets nowhere. Nothing when it's been seen too briefly.
    FVector Going() const
    {
        if (Trail.Num()<2 || Trail.Last().Time-Trail[0].Time<.35f) return FVector::ZeroVector;
        const FVector Off=Trail.Last().At-Trail[0].At;
        return FVector(Off.X,Off.Y,0)/double(Trail.Last().Time-Trail[0].Time);
    }

    void Observe(const FVector& Here,const FVector& Observer,float Time,float Turn)
    {
        const float Delta=Time-Seen;
        if (Delta<0.f || Delta>30.f) Rush=Weave=0.f;
        // Farther than anyone runs, it has likely died and is back with nothing.
        if (Delta<0.f || FVector::Dist(Position,Here)>Delta*700.+64.) ForgetGear();
        if (Delta<=0.f || Delta>.3f || FVector::Dist(Position,Here)>Delta*600.+16.)
        {
            Trail.Reset();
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
        Trail.Add({Here,Time});
        while (Time-Trail[0].Time>1.5f || Trail.Num()>20) Trail.RemoveAt(0);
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
        else if (Sample.StartsWith(TEXT("player/")) && Sample.Contains(TEXT("/death")))
        {
            LastWound=ReloadUntil=-1000.f; ForgetGear();
        }
        else if (Sample==TEXT("weapons/railgf1a.wav") || Sample==TEXT("weapons/railgun/railgf1a.wav"))
        {
            // A short opportunity even against Haste. No access to their weapon timer.
            ReloadUntil=Time+.85f;
            return true;
        }
        // Quake II's slow ones, by how long id's frames keep them from firing
        // again, less a little to be away in.
        else if (Sample==TEXT("weapons/sshotf1b.wav") || Sample==TEXT("weapons/shotgf1b.wav") || Sample==TEXT("weapons/grenlf1a.wav"))
        {
            ReloadUntil=Time+.9f;
            return true;
        }
        else
        {
            const bool bBeam=Sample==TEXT("weapons/lhit.wav") || Sample==TEXT("weapons/lightning/lg_fire.wav");
            if (!bBeam && Sample!=TEXT("weapons/sgun1.wav") && Sample!=TEXT("weapons/rocklf1a.wav") &&
                Sample!=TEXT("weapons/rocket/rocklf1a.wav")) return false;
            if (Sample==TEXT("weapons/rocklf1a.wav")) ReloadUntil=Time+.65f;	// Quake II's launcher
            Shot(bBeam,Time);
            return true;
        }
        return false;
    }

    bool SoundsWounded(float Time) const { return Time>=LastWound && Time-LastWound<1.5f; }
    // Between shots with a slow gun, as heard.
    bool Reloading(float Time) const { return Time<ReloadUntil && ReloadUntil-Time<=.9f; }
    void ForgetGear()
    {
        LastSparks=PowersSeen=FlashAt=-1000.f; bSparksPending=false;
        for (float& One : Changed) One=-1.f;
    }
    // Every time it's in sight, before the two below. LastThought is when the
    // bot last looked around, whether or not it saw this one.
    void Look(float Time,float LastThought)
    {
        bWatching=FMath::Abs(LastThought-LookedLast)<=.001f;
        LookedBefore=LookedLast;
        if (Time<LookedLast || Time-LookedLast>.2f)
        {
            LookedSince=Time;
            for (float& One : Changed) One=-1.f;
        }
        LookedLast=Time;
    }
    // The latest sparks from its power armor. Each is taken in a reaction
    // after it was made: under steady fire the ones that follow don't put that
    // off, and wait their turn.
    void SeeSparks(bool bFull,float When,float Time,float Reaction)
    {
        if (bSparksPending && Time-SparksAt>=Reaction)
        {
            bSparksPending=false; bShield=bSparksShield; LastSparks=SparksAt;
        }
        // Made while it was in sight: now, just after the bot last saw it, or
        // between two looks one after the other. Not while it was away,
        // however short that was.
        const bool bSeen=FMath::Abs(When-Time)<=.001f || FMath::Abs(When-LookedBefore)<=.001f ||
            (bWatching && When>LookedBefore && When<Time);
        if (!bSparksPending && When!=SparksAt && bSeen)
        {
            bSparksPending=true; bSparksShield=bFull; SparksAt=When;
        }
    }
    // 0 for none known, 1 for a power screen and 2 for a shield. It can run out unseen.
    int32 PowerArmor(float Time) const { return Time>=LastSparks && Time-LastSparks<6.f ? (bShield ? 2 : 1) : 0; }
    // What shows on it now. Each powerup is timed by itself, from when it
    // came or went, or from when it came into sight.
    void SeePowers(int32 Shown,float Time,float Reaction)
    {
        Powers=KnownPowers(Time);
        // Regeneration flashes once a second. The flash is what it reacts to,
        // though it may be over by then, and only a second without one tells
        // that it has ended.
        if (Shown&BOTPOWER_REGEN) FlashAt=Time;
        else if (Time-FlashAt<1.1f) Shown|=BOTPOWER_REGEN;
        else if (Time-LookedSince<1.1f) Shown|=Powers&BOTPOWER_REGEN;
        for (int32 I=0; I<4; ++I)
        {
            const int32 One=1<<I;
            if ((Shown&One)==(Powers&One)) { Changed[I]=-1.f; continue; }
            if (Changed[I]<0.f) Changed[I]=Time;
            if (Time-Changed[I]>=Reaction) { Powers^=One; Changed[I]=-1.f; }
        }
        PowersSeen=Time;
    }
    int32 KnownPowers(float Time) const { return Time>=PowersSeen && Time-PowersSeen<3.f ? Powers : 0; }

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
