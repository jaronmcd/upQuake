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
#include "QuakeBotSteering.h"
#include "QuakeBotOpponent.h"
#include "QuakeBotTactics.h"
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

static void Resources()
{
    FInventory I;
    auto& A=I.Arms;
    auto& Has=A.Has;
    Has.game=2;
    botitem_t Item{};
    Item.kind=BOTITEM_AMMO;
    Item.weapons=(1u<<8)|(1u<<10);
    Item.cells=Item.gain=50;
    auto Worth=[&](float Health=100.f,float Wait=0.f) { return A.ItemWeight(Item,Health,.5f,false,0.f,Wait); };
    assert(Worth()==0.);
    Has.held=1u<<7;
    assert(Worth()>90.);
    FQuakeBotArms::FSituation Now;
    assert(A.Use(Now)==0);
    Has.cells=5;
    assert(A.Use(Now)==21);
    Has.power=1;
    assert(A.Use(Now)==0);
    Has.cells=80;
    assert(Worth()==0.);
    Has.held=(1u<<1)|(1u<<2);
    Give(I,4,40);
    Now.bEnemy=true;
    assert(A.Use(Now)==0);
    A.ContactSeconds=.5f;
    assert(A.Use(Now)==16);
    Now.bQuad=true;
    assert(A.Use(Now)==0);
    Now.Health=55;
    assert(A.Use(Now)==17);
    Now.bInvulnerable=true;
    assert(A.Use(Now)==0);
    Now={};
    Now.WaterLevel=3;
    Now.bLowAir=true;
    Has.held=(1u<<3)|(1u<<4);
    assert(A.Use(Now)==19);
    Has.breather=12;
    assert(A.CanBreathe() && !A.Use(Now));
    Now.bBurning=true;
    assert(A.Use(Now)==18);
    Has.suit=10;
    assert(!A.Use(Now));
    Has.held=1u<<5;
    Now.bEnemy=true;
    assert(A.Use(Now)==20);
    Has.silenced=10;
    assert(!A.Use(Now));

    I={};
    Has.game=3;
    Now={};
    Now.Health=40;
    Has.held=1u<<2;
    assert(A.Use(Now)==24);
    Has.regen=6;
    assert(!A.Use(Now));
    Now.bRecentlyHurt=true;
    assert(A.Use(Now)==24);
    Now.bRecentlyHurt=false;
    Now.bEnemy=true;
    assert(A.Use(Now)==24);
    Now.bEnemy=false;
    Now.Health=20;
    assert(A.Use(Now)==24);
    Now.bBurning=true;
    Now.Health=55;
    Has.held=1u<<1;
    assert(A.Use(Now)==24);
    Has.suit=5;
    assert(A.CanBreathe() && !A.Use(Now));
    Item={};
    Item.kind=BOTITEM_HEALTH;
    Item.gain=25;
    Item.healthRoom=35;
    assert(Worth(65,3)==0. && Worth(20,3)>150.);
    const double Healing=Worth(65);
    Has.regen=0;
    assert(Worth(65)>Healing);
    Item.kind=BOTITEM_ARMOR;
    Item.gain=0;
    Item.armorDecay=5;
    assert(Worth()==0. && Worth(100,5)>0. && Worth(100,5)==Worth(100,12));
}

static void Protection()
{
    FQuakeBotTactics::FContext Context;
    Context.bVisibleEnemy=true;
    Context.Distance=400.;
    auto& Has=Context.Inventory.Arms.Has;
    auto Fight=[&]() { return FQuakeBotTactics().Update(Context,10); };
    Has.game=2;
    Give(Context.Inventory,4,80);
    Has.held=1u<<7;
    Has.power=1;
    const auto Empty=Fight();
    Has.cells=60;
    assert(Fight().Confidence>Empty.Confidence);
    Context.Inventory={};
    Has.game=3;
    Give(Context.Inventory,2,80);
    const auto Normal=Fight();
    Has.haste=5;
    assert(Fight().Confidence>Normal.Confidence);
    Has.haste=.1f;
    assert(Fight().Confidence==Normal.Confidence);
    Has.suit=10;
    assert(Fight().Confidence>Normal.Confidence);
    Context.Health=20;
    assert(Fight().bRetreat);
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

static void Steering()
{
    const FVector Run(320,0,0),Left(0,320,0),Stop(0,0,0);
    FQuakeBotStyle Quick,Steady;
    Quick.SteeringResponse=.85f;
    Quick.SteeringDamping=.35f;
    Steady.SteeringResponse=.35f;
    Steady.SteeringDamping=.75f;
    FQuakeBotStyle Damped=Quick;
    Damped.SteeringDamping=Steady.SteeringDamping;
    assert(!(Quick==Damped) && !(Steady==Damped));

    for (int Game : {0,2,3})
    for (double Dt : {1./72.,.03,.05})
    {
        FQuakeBotSteering A,B,C;
        assert(A.Step(Run,Stop,Quick,Game,1,Dt)==Run);
        B.Step(Run,Stop,Steady,Game,1,Dt);
        C.Step(Run,Stop,Damped,Game,1,Dt);
        const FVector Middle=C.Step(Left,Run,Damped,Game,2,Dt);
        const FVector Fast=A.Step(Left,Run,Quick,Game,2,Dt);
        const FVector Slow=B.Step(Left,Run,Steady,Game,2,Dt);
        assert(Fast.Y>Middle.Y && Middle.Y>Slow.Y && Slow.Y>0. && Fast.X>0.);
        for (int I=3; I<=40; ++I)
            assert(A.Step(Left,Left,Quick,Game,I,Dt).Size2D()<=320.001);
        assert((A.Wish-Left).Size2D()<.1);

        // A sustained reversal must still take effect promptly.
        for (int I=1; I*Dt<=.15; ++I) A.Step(-Left,Left,Quick,Game,40+I,Dt);
        assert(A.Wish.Y<-100.);
        A.Reset();
        assert(A.Step(Run,Stop,Quick,Game,60,Dt)==Run);
        assert(A.Step(Stop,Run,Quick,Game,61,Dt)==Stop);
        assert(A.Step(-Run,Run,Quick,Game,62,Dt)==-Run);
        assert(A.Step(Left,Run,Quick,Game,64,Dt)==Left);
        assert(A.Step(Run,Run,Quick,Game,65,.2)==Run);

        // Steering corrects lateral drift, without responding to vertical speed.
        assert(A.Step(Run,FVector(0,0,600),Quick,Game,66,Dt)==Run);
        assert(A.Step(Run,Left,Quick,Game,67,Dt).Y<0.);
        assert(A.Step(Left,Run,Quick,Game==2 ? 3 : 2,68,Dt)==Left);

        // Alternating full reversals shouldn't reach the feet at full strength.
        FQuakeBotSteering Jitter;
        for (int I=1; I<=60; ++I)
            Jitter.Step(I%2 ? Run : -Run,Stop,Steady,Game,I,Dt);
        assert(Jitter.Requested.Count==59 && Jitter.Filtered.Count<5);
        assert(Jitter.Wish.Size2D()<100.);
    }
}

static void Panic()
{
    FQuakeBotStyle Calm,Jumpier;
    Calm.Composure=1.f;
    Jumpier.Composure=0.f;
    FQuakeBotSteering A,B;
    A.UpdatePanic(Calm,1.f,25.f,false);
    B.UpdatePanic(Jumpier,1.f,25.f,false);
    assert(A.Panic==.25f && B.Panic==.5f);
    B.Reset(); // A dodge interrupts steering, not the reaction to a hit.
    B.UpdatePanic(Jumpier,2.25f,25.f,false);
    assert(B.Panic==.75f);
    A.UpdatePanic(Calm,3.f,200.f,false);
    B.UpdatePanic(Jumpier,3.f,200.f,false);
    assert(A.Panic==1.f && B.Panic==1.f);
    Calm.PanicRecovery=1.f;
    Jumpier.PanicRecovery=0.f;
    A.UpdatePanic(Calm,5.f,0.f,false);
    B.UpdatePanic(Jumpier,5.f,0.f,false);
    assert(A.Panic==0.f && B.Panic>.33f);
    B.UpdatePanic(Jumpier,6.f,0.f,false);
    assert(B.Panic==0.f);
    B.UpdatePanic(Jumpier,7.f,50.f,false);
    B.UpdatePanic(Jumpier,7.1f,0.f,true);
    B.UpdatePanic(Jumpier,7.2f,0.f,false);
    assert(B.Panic==0.f);

    const FVector Run(320,0,0),Turn(0,320,0);
    for (int Game : {0,2,3})
    for (double Dt : {1./72.,.03,.05})
    {
        FQuakeBotSteering Normal,Hurt;
        Normal.Step(Run,Run,Calm,Game,1,Dt);
        Hurt.Step(Run,Run,Calm,Game,1,Dt);
        Hurt.UpdatePanic(Calm,1.f,100.f,false);
        const FVector Usual=Normal.Step(Turn,Run,Calm,Game,2,Dt);
        const FVector Urgent=Hurt.Step(Turn,Run,Calm,Game,2,Dt);
        assert(Urgent.Y>Usual.Y && Urgent.Size2D()<=320.001);
        for (int I=3; I<=40; ++I)
            assert(Hurt.Step(Turn,Turn,Calm,Game,I,Dt).Size2D()<=320.001);
        assert((Hurt.Wish-Turn).Size2D()<.1);
    }
}

int main()
{
    Panic();
    Steering();
    Quake2();
    Quake3();
    Resources();
    Protection();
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
