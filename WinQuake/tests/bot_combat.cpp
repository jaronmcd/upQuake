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
#include "QuakeBotAim.h"
#include "QuakeBotOpponent.h"
#include "QuakeBotWeapons.h"
#include <cassert>

// The only platform constant these decisions need.
const FVector FVector::ZeroVector(0,0,0);

using FInventory=FQuakeBotWeapons::FInventory;

static void Give(FInventory& I,int Gun,int Shots)
{
    I.Arms.Has.have|=1u<<Gun;
    I.Arms.Has.shots[Gun]=Shots;
}

static auto Pick(const FInventory& I,double Distance=400.)
{
    return FQuakeBotWeapons::Choose(I,Distance,0.,I.Arms.InHand().Like,.5f);
}

static void Quake2()
{
    FInventory I;
    auto& A=I.Arms;
    A.Has.game=2;
    A.Has.weapon=4;
    Give(I,4,80);
    Give(I,5,80);
    assert(Pick(I).Gun==4);
    A.ContactSeconds=.5f;
    assert(Pick(I).Gun==5);
    Give(I,4,12);
    Give(I,5,12);
    assert(Pick(I).Gun==4);

    Give(I,4,80);
    Give(I,5,80);
    Give(I,9,1);
    assert(Pick(I).Gun==5);
    A.bSoundsWounded=true;
    assert(Pick(I).Gun==9);
    A.Has.weapon=5;
    A.Has.spinning=1;
    assert(Pick(I).Gun==5);
    A.bHeardRail=true;
    assert(A.Spacing()<1.f);

    I={};
    A.Has.game=2;
    A.Has.weapon=1;
    Give(I,1,-1);
    Give(I,10,1);
    A.Has.cells=50;
    assert(Pick(I).Gun==1);
    A.ContactSeconds=.5f;
    assert(Pick(I).Gun==10 && Pick(I).Impulse==15);
    assert(Pick(I,200).Gun==1);
    A.Weave=.8f;
    assert(Pick(I).Gun==1);
    A.Weave=0.f;
    A.Has.power=1;
    assert(Pick(I).Gun==1);
    A.Has.cells=60;
    assert(Pick(I).Gun==10);
    A.Has.weapon=10;
    A.Has.charging=1;
    A.Has.cells=9;
    Give(I,10,0);
    assert(Pick(I).Gun==10 && !A.CanFire(10));
    A.Has.charging=0;
    Give(I,4,80);
    Give(I,8,9);
    assert(Pick(I).Gun==4);
    A.Has.power=0;
    assert(Pick(I).Gun==8);
}

static void Quake3()
{
    FInventory I;
    auto& A=I.Arms;
    A.Has.game=3;
    A.Has.weapon=7;
    Give(I,6,80);
    Give(I,7,0);
    A.Has.refire=1200;
    assert(A.CoolingRail() && A.Spacing()>1.f && Pick(I).Gun==7);
    A.Has.refire=200;
    assert(A.CoolingRail() && A.Spacing()==1.f);
    A.Has.refire=0;
    assert(!A.CoolingRail() && Pick(I).Gun==6);
    A.Has.weapon=6;
    A.bHeardRail=true;
    assert(A.TrackingBeam() && A.Spacing()<1.f);
    Give(I,7,1);
    assert(Pick(I).Gun==6);
    A.bSoundsWounded=true;
    assert(Pick(I).Gun==7 && Pick(I,200).Gun==6);

    A.Has.weapon=8;
    Give(I,8,12);
    assert(!A.ContinuePlasma(true,350));
    A.Has.refire=60;
    assert(A.ContinuePlasma(true,350));
    assert(!A.ContinuePlasma(false,350));
    assert(!A.ContinuePlasma(true,100) && !A.ContinuePlasma(true,850));
    Give(I,8,5);
    assert(!A.ContinuePlasma(true,350));
    Give(I,8,12);
    A.Has.game=2;
    assert(!A.ContinuePlasma(true,350));
}

static void Sounds()
{
    FQuakeBotOpponent O;
    assert(!O.Hear(TEXT("player/pain1.wav"),1.f) && !O.SoundsWounded(1.f));
    O.Hear(TEXT("player/male/pain25_2.wav"),2.f);
    assert(O.SoundsWounded(3.f) && !O.SoundsWounded(3.6f));
    O.Hear(TEXT("player/sarge/pain50_1.wav"),4.f);
    assert(O.SoundsWounded(4.2f));
    O.Hear(TEXT("items/health1.wav"),4.3f);
    assert(!O.SoundsWounded(4.5f));
    O.Hear(TEXT("player/male/pain50_1.wav"),5.f);
    O.Hear(TEXT("player/male/pain75_1.wav"),5.2f);
    assert(!O.SoundsWounded(5.3f));
    assert(O.Hear(TEXT("weapons/railgf1a.wav"),6.f) && O.JustRailed(6.5f));
    assert(!O.JustRailed(7.f));
    assert(O.Hear(TEXT("weapons/railgun/railgf1a.wav"),8.f) && O.JustRailed(8.5f));
    assert(O.Hear(TEXT("weapons/rocket/rocklf1a.wav"),9.f) && O.Rockets>0.f);
    assert(O.Hear(TEXT("weapons/lightning/lg_fire.wav"),10.f) && O.Lightning>0.f);
}

// Identical hand and target. Measure the time on target after acquisition.
static int Crossing(double Follow)
{
    FQuakeBotAim Aim;
    Aim.Seed(1);
    FVector View=FVector::ZeroVector;
    FString Error;
    int ReadyFrames=0;
    for (int i=0;i<120;++i)
    {
        const FVector Bearing(0,i*.9,0);
        bool Ready=false;
        FVector Next;
        assert(Aim.Update(2,View,Bearing,i/60.f,1.f/60.f,3.f,Next,Ready,Error,64u,0.,Follow));
        if (i<5) assert(!Ready && Next.IsZero());
        assert(FMath::Abs(Next.Y-View.Y)<=6.001); // skill 3 caps a turn at 360 degrees/s
        if (i>=30 && Ready) ++ReadyFrames;
        View=Next;
    }
    return ReadyFrames;
}

int main()
{
    Quake2();
    Quake3();
    Sounds();
    const FVector Direction(320,0,0),Across(0,300,0);
    const double Follow=FQuakeBotAim::BeamYaw(Direction,Across,3.f,0.f);
    assert(Follow>45. && Follow<46.);
    assert(FQuakeBotAim::BeamYaw(Direction,-Across,3.f,0.f)==-Follow);
    assert(FQuakeBotAim::BeamYaw(Direction,Across,3.f,1.f)<Follow);
    assert(FQuakeBotAim::BeamYaw(Direction,Direction,3.f,0.f)==0.);
    assert(FQuakeBotAim::BeamYaw(FVector::ZeroVector,Across,3.f,0.f)==0.);
    assert(Crossing(Follow)>Crossing(0.));
    puts("Bot combat tests passed");
}
