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
    A.bReloading=true;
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
    A.bReloading=true;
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

static void Positions()
{
    // Only a rocket waits for a landing: neither BFG does, though both are
    // otherwise fought with like a rocket launcher.
    FQuakeBotArms A;
    assert(!A.TimesLandings() && !A.PushesBeside(5) && !A.PushesBeside(7));
    for (const int32 Game : {2,3})
    {
        A.Has.game=Game;
        for (int32 Which=1; Which<=10; ++Which)
        {
            A.Has.weapon=Which; A.bFoeSuited=false;
            const bool bRocket=Which==(Game==2 ? 7 : 5);
            assert(A.TimesLandings()==bRocket);
            assert(A.PushesBeside(Which)==(bRocket || (Game==3 && Which==9)));
            // Their blasts do nothing to a battle suit.
            A.bFoeSuited=true;
            assert(!A.TimesLandings() && !A.PushesBeside(Which));
        }
    }
    // By a drop a rocket is worth more, and Quake II's BFG no more than it was.
    FInventory I;
    I.Arms.Has.game=2; I.Arms.ContactSeconds=1.f;
    Give(I,7,10); Give(I,10,2);
    const auto Worth=[&](int32 Which) { return I.Arms.Utility(Which,500.,0.,800.f,.5f,1.f); };
    const double Rocket=Worth(7),Ball=Worth(10);
    I.Arms.bFoeAtDrop=true;
    assert(Worth(7)>Rocket && Ball>0. && Worth(10)==Ball);
    I.Arms.bFoeSuited=true;
    const double Suited=Worth(7);
    I.Arms.bFoeAtDrop=false;
    assert(Worth(7)==Suited);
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
    assert(O.Hear(TEXT("weapons/railgf1a.wav"),6.f) && O.Reloading(6.5f));
    assert(!O.Reloading(7.f));
    assert(O.Hear(TEXT("weapons/railgun/railgf1a.wav"),8.f) && O.Reloading(8.5f));
    assert(O.Hear(TEXT("weapons/rocket/rocklf1a.wav"),9.f) && O.Rockets>0.f);
    assert(O.Hear(TEXT("weapons/lightning/lg_fire.wav"),10.f) && O.Lightning>0.f);
}

// What shows on an opponent, and what's made of it
// What shows is taken in a reaction after it first did, whatever follows it.
static void Reactions()
{
    const float Reaction=.12f;
    FQuakeBotOpponent O;
    auto See=[&](int32 Frame,int32 Shown,float Sparks) {
        const float Time=10.f+Frame*.03f;
        O.Look(Time,Time-.03f);
        O.SeePowers(Shown,Time,Reaction);
        if (Sparks>0.f) O.SeeSparks(true,Sparks,Time,Reaction);
        return Time;
    };
    // Long in sight and unhurt, then hit every frame
    int32 Frame=0;
    for (; Frame<30; ++Frame) See(Frame,0,9.f);		// made before it was in sight
    assert(!O.PowerArmor(11.f));
    const int32 Hit=Frame;
    for (; Frame<Hit+250; ++Frame)
    {
        const float Time=See(Frame,0,10.f+Frame*.03f);
        assert(Frame>=Hit+4 || !O.PowerArmor(Time));
        assert(Frame<Hit+5 || O.PowerArmor(Time)==2);	// and it doesn't lapse
    }
    // A powerup picked up in plain sight, another before that's been taken in
    const int32 Got=Frame;
    for (; Frame<Got+20; ++Frame)
    {
        const float Time=See(Frame,BOTPOWER_GLOW|(Frame>=Got+3 ? BOTPOWER_SUIT : 0),0.f);
        const int32 Known=O.KnownPowers(Time);
        assert(Frame>=Got+4 || !Known);
        assert(Frame<Got+5 || (Known&BOTPOWER_GLOW));
        assert(Frame>=Got+7 || !(Known&BOTPOWER_SUIT));
        assert(Frame<Got+8 || (Known&BOTPOWER_SUIT));
    }
    // One that ran out is missed as late as it was noticed.
    const int32 Gone=Frame;
    for (; Frame<Gone+10; ++Frame)
    {
        const bool bKnown=O.KnownPowers(See(Frame,0,0.f))!=0;
        assert(Frame>=Gone+4 || bKnown);
        assert(Frame<Gone+5 || !bKnown);
    }
    // A glimpse doesn't count toward the next.
    See(Frame,BOTPOWER_GLOW,0.f);
    for (int32 I=0; I<4; ++I) assert(!O.KnownPowers(See(Frame+20+I,BOTPOWER_GLOW,0.f)));
    assert(O.KnownPowers(See(Frame+25,BOTPOWER_GLOW,0.f)));
    // Hit behind something, for as long as it takes to notice nothing's there
    for (const int32 Away : {2,4,6})
    {
        O=FQuakeBotOpponent();
        for (Frame=0; Frame<10; ++Frame) See(Frame,0,0.f);
        for (int32 I=0; I<20; ++I) assert(!O.PowerArmor(See(Frame+Away+I,0,10.f+(Frame+Away-1)*.03f)));
        // The same just after it was last seen does show.
        O=FQuakeBotOpponent();
        for (Frame=0; Frame<10; ++Frame) See(Frame,0,0.f);
        for (int32 I=0; I<20; ++I) See(Frame+Away+I,0,10.f+(Frame-1)*.03f);
        assert(O.PowerArmor(See(Frame+Away+20,0,0.f))==2);
    }
    // Regeneration shows for a tenth of a second, less than it takes to react.
    O=FQuakeBotOpponent();
    auto Flash=[](int32 I) { return I%100<10 ? BOTPOWER_REGEN : 0; };	// hundredths of a second
    auto Watch=[&](int32 I,int32 Shown) {
        const float Time=20.f+I*.01f;
        O.Look(Time,Time-.01f);
        O.SeePowers(Shown,Time,Reaction);
        return O.KnownPowers(Time);
    };
    for (int32 I=30; I<600; ++I)
    {
        const int32 Known=Watch(I,Flash(I));
        assert(I>=112 || !Known);			// it came between flashes
        assert(I<113 || Known==BOTPOWER_REGEN);	// and it's known between the ones that follow
    }
    // Back from out of sight between flashes, it's still known; and forgotten once one is missed.
    for (int32 I=720; I<799; ++I) assert(Watch(I,0)==BOTPOWER_REGEN);
    for (int32 I=799; I<900; ++I) Watch(I,0);
    assert(!Watch(900,0));
}

static void Cues()
{
    FQuakeBotOpponent O;
    const FVector Here(100,0,0),Me(0,0,0);
    O.Observe(Here,Me,1.f,0.f);
    assert(O.Hear(TEXT("weapons/sshotf1b.wav"),1.f) && O.Reloading(1.5f) && !O.Reloading(2.f));
    assert(O.Hear(TEXT("weapons/rocklf1a.wav"),3.f) && O.Reloading(3.5f) && !O.Reloading(3.7f));
    O.Hear(TEXT("weapons/machgf1b.wav"),4.f);
    assert(!O.Reloading(4.1f));
    assert(!O.PowerArmor(5.f) && !O.KnownPowers(5.f));
    O.Look(5.f,4.97f);
    O.SeeSparks(true,5.f,5.f,0.f);
    O.SeeSparks(true,5.f,5.f,0.f);
    O.SeePowers(BOTPOWER_SUIT,5.f,0.f);
    assert(O.PowerArmor(8.f)==2 && O.KnownPowers(7.f)==BOTPOWER_SUIT);
    assert(!O.PowerArmor(11.5f) && !O.KnownPowers(8.5f));
    // Neither outlasts the life it was seen in.
    O.Observe(Here,Me,5.1f,0.f);
    O.Observe(FVector(1500,0,0),Me,5.6f,0.f);
    assert(!O.PowerArmor(5.7f) && !O.KnownPowers(5.7f));
    O.Look(6.f,5.97f);
    O.SeeSparks(false,6.f,6.f,0.f);
    O.SeeSparks(false,6.f,6.f,0.f);
    O.SeePowers(BOTPOWER_GLOW,6.f,0.f);
    assert(O.PowerArmor(6.1f)==1);
    O.Hear(TEXT("player/male/death2.wav"),6.2f);
    assert(!O.PowerArmor(6.3f) && !O.KnownPowers(6.3f));
    Reactions();

    // Against a battle suit, what hits rather than what bursts
    FInventory I;
    auto& A=I.Arms;
    A.Has.game=3;
    A.Has.weapon=5;
    Give(I,5,20);
    Give(I,8,80);
    assert(Pick(I).Gun==5);
    A.bFoeSuited=true;
    assert(Pick(I).Gun==8);
    // A slug doesn't finish someone behind a shield.
    I={};
    A.Has.game=2;
    A.Has.weapon=5;
    Give(I,5,80);
    Give(I,9,5);
    A.ContactSeconds=1.f;
    A.bSoundsWounded=true;
    assert(Pick(I).Gun==9);
    A.bFoeShielded=true;
    assert(Pick(I).Gun==5);
    A.Has.weapon=3;
    assert(A.Spacing()==1.f);
    A.bReloading=true;
    assert(A.Spacing()<1.f);

    FQuakeBotTactics::FContext Context;
    Context.bVisibleEnemy=true;
    Context.Distance=400.;
    Context.Inventory.Arms.Has.game=3;
    Give(Context.Inventory,2,80);
    Give(Context.Inventory,5,20);
    auto Fight=[&]() { return FQuakeBotTactics().Update(Context,10); };
    const auto Even=Fight();
    assert(!Even.bRetreat && Even.bChase);
    Context.FoeArmor=1;
    const auto Screen=Fight();
    Context.FoeArmor=2;
    assert(Screen.Confidence<Even.Confidence && Fight().Confidence<Screen.Confidence);
    Context.FoeArmor=0;
    Context.FoePowers=BOTPOWER_REGEN;
    assert(Fight().bChase);
    Context.FoePowers=BOTPOWER_GLOW;
    assert(!Fight().bChase);
    Context.Health=70;
    assert(Fight().bRetreat);
    Context.Inventory.Items|=1u<<22;	// one of its own
    assert(!Fight().bRetreat);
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
    Positions();
    Sounds();
    Cues();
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
