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
#include "QuakeBotArms.h"
#include "QuakeBotAim.h"

namespace
{
    using FGun=FQuakeBotArms::FGun;
    constexpr uint32 Axe=4096u,Shotgun=1u,Double=2u,Nails=4u,Super=8u,Grenades=16u,Rockets=32u,Lightning=64u;
    constexpr FGun None={0,0,0,0,0};

    // By q2weapon_t. Thrown grenades are left alone: they're cooked by holding the trigger.
    constexpr FGun Quake2[]={None,
        {1,Nails,1000,0,0},             // blaster
        {2,Shotgun,0,40,10},
        {3,Double,0,75,8},
        {4,Shotgun,0,70,60},            // machinegun
        {5,Shotgun,0,115,80},           // chaingun
        {6,Grenades,600,45,5},
        {7,Rockets,650,140,8},
        {8,Super,1000,120,60},          // hyperblaster
        {9,FQuakeBotArms::Rail,0,135,8},
        {15,Rockets,400,90,1},          // BFG
        None};
    // By q3weapon_t
    constexpr FGun Quake3[]={None,
        {1,Axe,0,0,0},                  // gauntlet
        {2,Shotgun,0,20,60},            // machinegun
        {3,Double,0,75,8},
        {4,Grenades,700,45,5},
        {5,Rockets,900,140,8},
        {6,Lightning,0,120,60},
        {7,FQuakeBotArms::Rail,0,135,6},
        {8,Super,2000,110,40},          // plasma gun
        {15,Rockets,2000,150,10}};      // BFG

    // Full to Near, then falling away by Loss a unit, to Least
    double Falling(double Full,double Range,double Near,double Loss,double Least)
    { return FMath::Max(Least,Full-FMath::Max(0.0,Range-Near)*Loss); }
}

const FQuakeBotArms::FGun& FQuakeBotArms::Gun(int32 Which) const
{
    if (Has.game==2 && Which>0 && Which<static_cast<int32>(std::size(Quake2))) return Quake2[Which];
    if (Has.game==3 && Which>0 && Which<static_cast<int32>(std::size(Quake3))) return Quake3[Which];
    return None;
}

bool FQuakeBotArms::CanFire(int32 Which) const
{ return Gun(Which).Impulse!=0 && (Has.have&(1u<<Which))!=0 && Has.shots[Which]!=0; }

bool FQuakeBotArms::IsArmed() const
{
    for (int32 Which=2; Which<16; ++Which) if (CanFire(Which)) return true;
    return false;
}

FQuakeBotArms::FThrow FQuakeBotArms::Throw() const
{
    if (Has.game==2) return {600.0,200.0,0.0,14.0};
    if (Has.game==3) return {700.0,0.0,.2,26.0};
    return {};
}

double FQuakeBotArms::Utility(int32 Which,double Distance,double Height,float Gravity,float Aggression,float RocketScale) const
{
    if (!CanFire(Which) || !FMath::IsFinite(Distance) || Distance<0 || !FMath::IsFinite(Height) || !FMath::IsFinite(Aggression)) return 0;
    const FGun& Held=Gun(Which);
    const double Range=FMath::Min(Distance,4096.0),Preference=FMath::Clamp(double(Aggression),0.0,1.0)-.5;
    double Worth=0;
    if (Held.Like==Axe)
        // It reaches 46 units from the eye, less than an axe.
        Worth=FMath::Abs(Height)>40.0 ? 0 : Distance<=60.0 ? 38.0+Preference*8.0 : FMath::Max(0.0,14.0-(Distance-60.0)*.1);
    else if (Held.Like==Grenades)
    {
        FQuakeBotAim::FLob Lob; const FThrow Thrown=Throw();
        const double Across=FMath::Sqrt(FMath::Max(0.0,Distance*Distance-Height*Height));
        if (Distance<170.0 || !FQuakeBotAim::Lob(FVector(0,0,Thrown.Height),FVector(Across,0,Height),Gravity,Lob,Thrown)) return 0;
        Worth=(80.0-FMath::Abs(Range-320.0)*.05+Preference*8.0)*(Height<-48.0 ? 1.15 : Height>64.0 ? .7 : 1.0);
    }
    else if (Has.game==2) switch (Which)
    {
    case 1: Worth=Falling(34,Range,300,.02,18); break;
    case 2: Worth=Falling(64,Range,0,.05,12); break;
    case 3: Worth=Falling(100+Preference*10.0,Range,0,.085,8); break;
    case 4: Worth=Falling(74,Range,500,.025,28); break;
    case 5:
        // At first it fires one round a tick, then two, then three.
        // A glimpse or an almost empty belt seldom pays for the spin-up.
        Worth=Falling(102,Range,450,.045,26);
        if (Has.spinning) Worth*=1.15;
        else if (ContactSeconds<.35f || Has.shots[Which]<16) Worth*=.78;
        break;
    // At 650 a second a rocket is easily stepped away from.
    case 7: Worth=Distance<180.0 || Distance>=1400.0 ? 0 : (94.0-FMath::Abs(Range-400.0)*.035+Preference*12.0)*(Height>128.0 ? .72 : 1.0); break;
    case 8: Worth=Falling(98,Range,400,.045,24); break;
    case 9: Worth=80.0+FMath::Min(Range,900.0)*.028; break;
    case 10:
        // The flash commits a slow ball eight weapon frames later. Wait
        // for a sustained sighting. A shield can spend the cells between
        // the flash and release, so leave it a reserve when choosing.
        if (Distance<250.0 || Distance>=1400.0 ||
            (!Has.charging && (ContactSeconds<.45f || Weave>.55f || (Has.power && Has.cells<60)))) return 0;
        Worth=104.0;
        break;
    }
    else switch (Which)
    {
    case 2: Worth=Falling(60,Range,600,.015,28); break;
    case 3: Worth=Falling(102+Preference*10.0,Range,0,.1,8); break;
    case 5: Worth=Distance<180.0 || Distance>=1800.0 ? 0 : (100.0-FMath::Abs(Range-500.0)*.025+Preference*12.0)*(Height>128.0 ? .75 : 1.0); break;
    // It reaches 768 units from the muzzle, and under water too.
    case 6: Worth=Distance>=740.0 ? 0 : Falling(106,Range,450,.08,0); break;
    case 7: Worth=80.0+FMath::Min(Range,1000.0)*.03; break;
    case 8: Worth=Falling(94,Range,450,.045,26); break;
    case 9: Worth=Distance<180.0 ? 0 : 116.0; break;
    }
    if (Held.Enough>0.f)
        Worth*=.75+.25*FMath::Clamp(double(Has.shots[Which])/Held.Enough,0.0,1.0);
    if (FMath::IsFinite(RocketScale) && RocketScale>0.f)
        Worth*=Which==Launcher() ? RocketScale : Held.Like==Lightning || Held.Like==Rail ? 1.0/RocketScale : 1.0;
    if (Has.game==2 && Has.power && Which==8 && Has.cells<=10) Worth*=.55;
    // A battle suit stops all of a blast and half of a direct hit.
    if (bFoeSuited) Worth*=Held.Like==Grenades ? .4 : Held.Like==Rockets ? .65 : 1.0;
    if (bFoeAtDrop && PushesBeside(Which) && Distance<=900.0) Worth*=1.35;
    else if (bFoeBeforeDrop && (Held.Like==Rail || Held.Like==Double || Held.Like==Lightning) && Distance<=900.0) Worth*=1.15;
    // A recent low-health cry makes a single slug attractive even with
    // few left. Don't abandon a running chaingun to draw it up close. A
    // power shield would take two thirds of it.
    if (Held.Like==Rail && bSoundsWounded && !bFoeShielded && Distance>=280.0 && !Has.spinning)
        Worth=FMath::Max(Worth,132.0);
    return Worth;
}

float FQuakeBotArms::Spacing() const
{
    // The railgun won't fire or switch during recovery. Give ground until
    // nearly ready. Press someone heard to fire a slow gun with a close-range one.
    if (CoolingRail() && Has.refire>250) return 1.3f;
    if (bReloading && (TrackingBeam() || Has.spinning || InHand().Like==Double)) return .8f;
    return 1.f;
}

bool FQuakeBotArms::ContinuePlasma(bool bAttacking,double Distance) const
{
    // Only finish a burst already under way during the short sight grace.
    return Has.game==3 && Has.weapon==8 && Has.refire>0 && bAttacking && Has.shots[8]>5 &&
        Distance>=128.0 && Distance<=800.0;
}

int32 FQuakeBotArms::Choose(double Distance,double Height,float Gravity,float Aggression,float RocketScale,bool bThrow,bool bHolding,double& OutUtility) const
{
    int32 Best=0; OutUtility=0;
    const auto Judge=[&](int32 Which) {
        return Gun(Which).Like==Grenades && !bThrow ? 0.0 : Utility(Which,Distance,Height,Gravity,Aggression,RocketScale)*Scale(Which);
    };
    if (bHolding && (Has.charging || CoolingRail()))
    {
        OutUtility=Judge(Has.weapon);
        return Has.weapon;
    }
    for (int32 Which=1; Which<16; ++Which)
    {
        const double Worth=Judge(Which);
        if (Worth>OutUtility) { OutUtility=Worth; Best=Which; }
    }
    if (!bHolding || !Has.weapon || Has.weapon==Best) return Best;
    // Theirs take most of a second to change, longer than Quake's.
    const double Held=Judge(Has.weapon);
    // The time that takes is in the chances, once those are judged.
    if (Held>0 && OutUtility<=(bJudged ? Held*1.12+4.0 : Held*1.18+6.0)) { OutUtility=Held; return Has.weapon; }
    return Best;
}

double FQuakeBotArms::ItemWeight(const botitem_t& Item,float Health,float Preference,bool bContested,float WaterLevel,float Wait) const
{
    double Gain=Item.gain;
    // Above max health Quake III armor loses one point a second. A pickup
    // that's full now may be useful by the time it comes back.
    if (Has.game==3 && Item.kind==BOTITEM_ARMOR && Item.armorDecay>0 && Wait>0.f)
        Gain+=.66*FMath::Min(float(Item.armorDecay),Wait);
    if (Gain<=0) return 0;
    Preference=FMath::IsFinite(Preference) ? FMath::Clamp(Preference,0.f,1.f) : .5f;
    const double Survival=1.2-.4*Preference,Equipment=.85+.3*Preference;
    // How short they are of what it's ammo for, of those they have
    double Need=0; bool bUses=false;
    for (int32 Which=1; Which<16; ++Which)
    {
        const FGun& Fed=Gun(Which);
        if (!(Item.weapons&Has.have&(1u<<Which)) || Fed.Enough<=0.f || Has.shots[Which]<0) continue;
        bUses=true;
        Need=FMath::Max(Need,FMath::Clamp(1.0-Has.shots[Which]/(Fed.Enough*2.0),0.0,1.0)*(.4+.6*FMath::Min(1.0,Fed.Worth/120.0)));
    }
    switch (Item.kind)
    {
    case BOTITEM_WEAPON:
        for (int32 Which=1; Which<16; ++Which)
            if (Item.weapons&~Has.have&(1u<<Which)) return Gun(Which).Worth*Equipment;
        return bUses ? 90.0*Need*Equipment : 0;
    case BOTITEM_AMMO:
    {
        double Worth=bUses ? (12.0+80.0*Need)*Equipment : 0;
        // A screen or shield can be the only reason to seek cells.
        if (Has.game==2 && Item.cells>0 && (Has.held&((1u<<6)|(1u<<7))))
        {
            const int32 Reserve=(Has.held&(1u<<7)) ? 50 : 30;
            const double Refill=FMath::Clamp(double(Reserve-Has.cells)/Reserve,0.,1.);
            Worth=FMath::Max(Worth,110.*Refill*FMath::Min(1.,Item.cells/25.)*Survival);
        }
        return Worth;
    }
    case BOTITEM_HEALTH:
    {
        if (Has.game==3 && Has.regen>0.f && Health>=40.f && !Item.past)
        {
            // Count only whole seconds before the pickup. Still seek help
            // when badly hurt, even with regeneration running.
            const double Restored=15.*FMath::FloorToInt(FMath::Clamp(Wait,0.f,Has.regen));
            Gain=FMath::Min(Gain,FMath::Max(0.,Item.healthRoom-Restored));
            if (Has.regen-Wait>=2.f) Gain*=.4;
        }
        const double Urgency=Health<40 ? 180.0 : Health<75 ? 110.0 : 35.0;
        const bool bMega=Item.past && Gain>=50;
        return (Urgency*FMath::Min(Gain/25.0,1.5)+(bMega ? Gain*.4 : 0.0))*Survival+(bMega && bContested ? 60.0 : 0.0);
    }
    case BOTITEM_ARMOR:
        return 110.0*FMath::Min(Gain/60.0,2.0)*Survival+(bContested ? 40.0*FMath::Min(Gain/60.0,1.0) : 0.0);
    case BOTITEM_POWERUP:   // Quake III's, which begin at once
    {
        static constexpr double Worth[]={0,160,120,90,95,130,30};
        if (Item.which==2 && WaterLevel>0.f) return 160.;
        if (Item.which==5 && Health<75.f) return 170.;
        return Item.which>0 && Item.which<static_cast<int32>(std::size(Worth)) ? Worth[Item.which] : 0;
    }
    case BOTITEM_HELD:
    {
        static constexpr double Two[]={0,140,150,35,15,10,80,110},Three[]={0,50,80};
        if (Has.game==2)
            return Item.which<=0 || Item.which>=static_cast<int32>(std::size(Two)) ? 0 : Item.which==3 && WaterLevel>0.f ? 100 : Two[Item.which];
        return Item.which>0 && Item.which<static_cast<int32>(std::size(Three)) ? Three[Item.which] : 0;
    }
    default:
        return 0;
    }
}

uint8 FQuakeBotArms::Use(const FSituation& Now) const
{
    const auto Carries=[&](int32 Which) { return (Has.held&(1u<<Which))!=0; };
    if (Has.game==2)
    {
        if (Now.bBurning && !Now.bInvulnerable && Has.suit<=0.f)
        {
            if (Carries(3)) return 18;
            if (Now.Health<60.f && Carries(2)) return 17;
        }
        if (Now.WaterLevel>=3.f && Now.bLowAir && !CanBreathe())
        {
            if (Carries(4)) return 19;
            if (Carries(3)) return 18;
        }
        if (!Has.power && Has.cells>0 && (Carries(6) || Carries(7))) return 21;
        if (Now.bEnemy)
        {
            if (!Now.bInvulnerable && Now.Health<70.f && Carries(2)) return 17;
            if (!Now.bQuad && IsArmed() && Carries(1) && (ContactSeconds>=.25f || Now.Health<50.f)) return 16;
            if (!Has.silenced && Carries(5)) return 20;
        }
    }
    else if (Has.game==3)
    {
        const bool bHazard=Now.bBurning && Has.suit<=0.f;
        if (Carries(2) && Now.Health<=45.f &&
            (Now.bEnemy || Now.bRecentlyHurt || bHazard || Now.Health<=25.f || Has.regen<2.f)) return 24;
        if (Carries(1) && ((Now.bEnemy && Now.Health<=30.f) || (bHazard && Now.Health<=60.f))) return 24;
    }
    return 0;
}
